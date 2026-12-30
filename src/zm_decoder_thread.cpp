#include "zm_decoder_thread.h"

#include "zm_monitor.h"
#include "zm_signal.h"
#include "zm_time.h"
#include "zm_utils.h"

#define AI_IN_DECODE 0

#if HAVE_QUADRA
#include "libavutil/hwcontext_ni_quad.h"
#endif

DecoderThread::DecoderThread(Monitor *monitor, bool start) :
  monitor_(monitor), terminate_(false), avg_send_us_(0), send_count_(0) {
  if (!start) return;
  thread_ = std::thread(&DecoderThread::Run, this);
  if (monitor_->CPUAffinity()) PinToCaptureCpuSet(thread_);
}

DecoderThread::~DecoderThread() {
  Stop();
  if (thread_.joinable()) thread_.join();
}

void DecoderThread::Start() {
  Stop();  // Signal any running thread to terminate first
  if (thread_.joinable()) thread_.join();
  terminate_ = false;
  thread_ = std::thread(&DecoderThread::Run, this);
  if (monitor_->CPUAffinity()) PinToCaptureCpuSet(thread_);
}

void DecoderThread::Stop() {
  terminate_ = true;
}

void DecoderThread::Join() {
  if (thread_.joinable()) thread_.join();
}

void DecoderThread::Run() {
  // Report a stack overflow on this thread like one in main.
  zmSetThreadAltStack();
  Debug(2, "DecoderThread::Run() for %d", monitor_->Id());

  while (!(terminate_ or zm_terminate)) {
    if (!Decode()) {
      if (!(terminate_ or zm_terminate)) {
        // We wait on the packetqueue condition variable instead of sleeping.
        // This allows us to wake up immediately when new packets are queued.
        Microseconds wait_for = monitor_->Active() ? Microseconds(ZM_SAMPLE_RATE) : Microseconds(ZM_SUSPENDED_RATE);
        Debug(2, "Waiting for %" PRId64 "us", int64(wait_for.count()));
        monitor_->GetPacketQueue()->wait_for(wait_for);
      }
    }
  }
  // Release any packets we sent to the codec but never received frames for.
  // The codec context is about to be (or has been) torn down for Pause /
  // reconnect; leaving stale entries would create a permanent latency
  // offset against the next codec context on resume.
  monitor_->flushDecoderQueue();

  if (monitor_->mVideoCodecContext) {
    avcodec_free_context(&monitor_->mVideoCodecContext);
    monitor_->mVideoCodecContext = nullptr;
  }
  // The next OpenDecoder() creates a fresh device; drop this one with the
  // context that referenced it.
  if (monitor_->decoder_hw_device_ctx) {
    av_buffer_unref(&monitor_->decoder_hw_device_ctx);
    monitor_->decoder_hw_device_ctx = nullptr;
  }
  monitor_->decoder_hw_pix_fmt = AV_PIX_FMT_NONE;
  if (monitor_->mAudioCodecContext) {
    avcodec_free_context(&monitor_->mAudioCodecContext);
    monitor_->mAudioCodecContext = nullptr;
  }
}

bool DecoderThread::Decode() {
  // Taken once, so every phase below works to the same mode
  const Monitor::DecodingOption effective_decoding =
      Monitor::EffectiveDecoding(monitor_->decoding, monitor_->GetFeedState());

  if (monitor_->decoding != Monitor::DECODING_NONE) {
    // Not fatal... because we can still record
    if ((!monitor_->mVideoCodecContext) and monitor_->camera->NeedsDecode()) {
      if (monitor_->OpenDecoder() > 0) {

        // The proper thing to do might be to remove packets until we hit a keyframe, then start inserting.
        // If we don't encounter a keyframe, then.... keep popping off until we get one.
        // If we have queued packets, need to stuff them into the decoder.
        bool sending = false;
        std::list<ZMPacketLock> new_decoder_queue;
        while (!monitor_->decoder_queue.empty() and !zm_terminate) {
          Debug(1, "Sending queued packets to new decoder %zu", monitor_->decoder_queue.size());
          // Inject current queue into the decoder.
          ZMPacketLock delayed_packet_lock = std::move(monitor_->decoder_queue.front());
          monitor_->decoder_queue.pop_front();
          auto delayed_packet = delayed_packet_lock.packet_;
#if 1

          if (delayed_packet->keyframe or sending) {
            int ret = delayed_packet->send_packet(monitor_->mVideoCodecContext);
            if (ret<0) Error("Failed sending packet %d", delayed_packet->image_index);
            sending = true;
            new_decoder_queue.push_back(std::move(delayed_packet_lock));
          } else {
            delayed_packet->decoded = true;
            delayed_packet->notify_all();
          }
#else
            delayed_packet->decoded = true;
#endif
        } // end while packets in queue
        if (new_decoder_queue.size()) monitor_->decoder_queue = std::move(new_decoder_queue);
        // A new decoder that was given nothing has no reference frames yet
        monitor_->decoder_needs_keyframe = !sending;
      } else {
        Debug(1, "Failed to open decoder, have %zu delayed packets to clear", monitor_->decoder_queue.size());
        while (!monitor_->decoder_queue.empty() and !zm_terminate) {
          ZMPacketLock delayed_packet_lock = std::move(monitor_->decoder_queue.front());
          monitor_->decoder_queue.pop_front();
          delayed_packet_lock.packet_->decoded = true;
          delayed_packet_lock.packet_->notify_all();
        }
      } // end if success opening codec
    } // end if ! mCodec
  } // end != DECODING_NONE

  ZMPacketLock packet_lock;
  std::shared_ptr<ZMPacket> packet;

  // ===========================================================================
  // PHASE 1: Try to receive a decoded frame from the decoder
  // ===========================================================================
  // We do receive BEFORE send (reverse of normal libavcodec workflow) because
  // we need to maintain packet locks on packets while they're in the decoder.
  // Packets in decoder_queue have been sent but not yet received.

  if (!monitor_->decoder_queue.empty()) {
    // If decoding is on-demand and no longer needed, flush rather than
    // trying to receive stale frames from the decoder.
    bool needs_decoding = Monitor::DecoderOutputWanted(effective_decoding, monitor_->GetDecodeDemand());

    if (!needs_decoding) {
      Debug(1, "Flushing decoder in phase 1: %zu packets queued but decoding no longer needed",
            monitor_->decoder_queue.size());
      avcodec_flush_buffers(monitor_->mVideoCodecContext);
      for (auto &lock : monitor_->decoder_queue) {
        if (lock.packet_) {
          lock.packet_->decoded = true;
          lock.packet_->notify_all();
        }
      }
      monitor_->decoder_queue.clear();
      monitor_->decoder_needs_keyframe = true;
      monitor_->packetqueue.notify_all();
      // Fall through to Phase 2 which will skip decoding for the current packet
    } else {
      Debug(2, "Decoder queue has %zu packets, trying receive_frame", monitor_->decoder_queue.size());
      auto &front_lock = monitor_->decoder_queue.front();
      auto front_packet = front_lock.packet_;

      int ret = front_packet->receive_frame(monitor_->mVideoCodecContext);
      if (ret > 0) {
        // Success - got a decoded frame; hand it to the packet it came from
        monitor_->decoder_requires_next_packet = false;
        av_frame_ptr frame = std::move(front_packet->in_frame);
        auto match = monitor_->MatchDecodedFrame(frame->pts);
        if (match == monitor_->decoder_queue.end()) {
          Debug(1, "Dropping decoded frame pts %" PRId64 ", older than every packet in the decoder queue", frame->pts);
          return true;
        }
        packet_lock = std::move(*match);
        monitor_->decoder_queue.erase(match);
        packet = packet_lock.packet_;
        packet->in_frame = std::move(frame);
        Debug(2, "Received frame for packet %d", packet->image_index);
        // Continue to PHASE 3 (frame processing)
      } else if (ret < 0) {
        // Decoder error
        Debug(1, "receive_frame failed: %d", ret);
        if (ret == AVERROR_EOF) {
          monitor_->CloseDecoder();
        }
        return false;
      } else {
        // EAGAIN - decoder needs more input, fall through to send another packet
        Debug(2, "receive_frame returned EAGAIN for packet %d", front_packet->image_index);
      }
    }
  }

  // ===========================================================================
  // PHASE 2: Get a new packet and send it to decoder (if needed)
  // ===========================================================================
  // Only if we didn't receive a frame above

  if (!packet) {
    // Throttle: don't queue too many packets in the decoder
    int max_keyframe = monitor_->packetqueue.get_max_keyframe_interval();
    if ((max_keyframe > 0) &&
        (monitor_->decoder_queue.size() > Monitor::DecoderQueueLimit(max_keyframe, monitor_->mVideoCodecContext))) {
      // Only reached when receiving above came back EAGAIN: the codec waits for
      // input, so holding it back would stop decoding for good. Start over from
      // the next keyframe.
      Warning("Decoder queue full (%zu packets) and the codec wants more input, flushing it", monitor_->decoder_queue.size());
      if (monitor_->mVideoCodecContext) avcodec_flush_buffers(monitor_->mVideoCodecContext);
      monitor_->flushDecoderQueue();
      monitor_->decoder_needs_keyframe = true;
    }

    // Get next packet from the main packet queue
    packet_lock = monitor_->packetqueue.get_packet(monitor_->decoder_it);
    packet = packet_lock.packet_;
    if (!packet) {
      Debug(2, "No packet available");
      return false;
    }

    // Audio packets don't need video decoding
    if (packet->codec_type != AVMEDIA_TYPE_VIDEO) {
      Debug(3, "Audio packet %d, marking decoded", packet->image_index);
      packet->decoded = true;
      packet->notify_all();
      monitor_->packetqueue.increment_it(monitor_->decoder_it, !monitor_->decoder_queue.empty());
      return true;
    }

    // Check if this packet needs to be sent to the decoder
    bool already_decoded = packet->image || packet->in_frame || !packet->packet->size;
    bool should_decode = !already_decoded
      && monitor_->SendToDecoder(effective_decoding, packet->keyframe, monitor_->GetDecodeDemand());

    if (!should_decode && !monitor_->decoder_queue.empty()) {
      // Viewer stopped (or decoding no longer needed) while packets were
      // queued in the decoder.  Flush the codec so we don't carry stale
      // state, and release all queued packet locks.
      Debug(1, "Flushing decoder: %zu packets queued but decoding no longer needed",
          monitor_->decoder_queue.size());
      avcodec_flush_buffers(monitor_->mVideoCodecContext);
      for (auto &lock : monitor_->decoder_queue) {
        if (lock.packet_) {
          lock.packet_->decoded = true;
          lock.packet_->notify_all();
        }
      }
      monitor_->decoder_queue.clear();
      monitor_->packetqueue.notify_all();
    }

    if (should_decode) {
      Debug(2, "Sending packet %d to decoder", packet->image_index);

      if (!monitor_->mVideoCodecContext) {
        Debug(1, "No decoder");
        packet->decoded = true;
        packet->notify_all();
        monitor_->packetqueue.increment_it(monitor_->decoder_it, (monitor_->decoder_queue.size() > 0));
        return 1;
      }
      Debug(1, "send_packet %d", packet->image_index);
      SystemTimePoint starttime = std::chrono::system_clock::now();
      int ret = packet->send_packet(monitor_->mVideoCodecContext);
      SystemTimePoint endtime = std::chrono::system_clock::now();

      // Track running average of send_packet duration. The window is named
      // because how long the seed takes to decay is derived from it.
      constexpr int kEmaWindow = 30;
      // Track running average of send_packet duration
      double send_us = std::chrono::duration_cast<Microseconds>(endtime - starttime).count();
      if (send_count_ == 0) {
        avg_send_us_ = send_us;
      } else {
        // EMA with alpha ~= 2/(N+1), N=30 gives alpha ~0.065
        constexpr double alpha = 2.0 / (kEmaWindow + 1);
        avg_send_us_ = alpha * send_us + (1.0 - alpha) * avg_send_us_;
      }
      send_count_++;

      // Warn when average decode rate can't keep up with the camera's
      // capture rate. capture_fps is smoothed at the source in UpdateFPS
      // so transient backlog-drain bursts don't trigger false positives.
      const int64_t now_us = std::chrono::duration_cast<Microseconds>(
          std::chrono::steady_clock::now().time_since_epoch()).count();
      double fps_d = monitor_->get_capture_fps();
      int fps = static_cast<int>(fps_d);
      double budget_us = (fps_d > 0) ? 1e6 / fps_d : 0;
      // Wait for the seed to wash out before believing the average. It is
      // seeded with the first send_packet, which opens the decoder session on
      // the card and allocates its frame pool, so it is far larger than any
      // steady-state call. At alpha 0.065 the seed still carries 39% of its
      // weight after 14 samples, which is all send_count_ >= fps required at
      // 14fps: a one-off half-second first call warned for several seconds
      // about a decoder that was keeping up perfectly well. Three time
      // constants leaves it under 2%.
      constexpr int kSeedSamples = 3 * kEmaWindow;
      // Once a minute while it lasts, not once a packet. A decoder that
      // cannot keep up says so fifteen times a second otherwise: one monitor
      // logged 19286 of these in a day, all saying the same thing.
      if ((fps > 0) && (send_count_ >= kSeedSamples)
          && decode_rate_worth_reporting(avg_send_us_, budget_us)
          && shed_report_due(now_us, last_slow_report_us_, kSlowReportIntervalUs)) {
        last_slow_report_us_ = now_us;
        Warning("send_packet avg %.1fms exceeds frame budget %.1fms (capture %dfps). Queue %zu, keyframe interval %d",
            avg_send_us_ / 1000.0, budget_us / 1000.0, fps,
            monitor_->decoder_queue.size(), monitor_->packetqueue.get_max_keyframe_interval());
      } else {
        Debug(3, "send_packet %d took %.3fs (avg %.1fms), capture %dfps",
            packet->image_index, send_us / 1e6, avg_send_us_ / 1000.0, fps);
      }

      if (ret == 0) {
        // EAGAIN - decoder's input buffer is full, need to drain first
        Debug(2, "send_packet returned EAGAIN, will retry");
        return true;
      } else if (ret < 0) {
        // Error
        Debug(1, "send_packet failed: %d", ret);
        monitor_->CloseDecoder();
        return false;
      }

      // The codec may hold the keyframe back until it gets more input (frame
      // threads, B-frame reordering), so let the packets after it through until
      // it returns a frame.
      if (packet->keyframe and (effective_decoding == Monitor::DECODING_KEYFRAMES
            or (effective_decoding == Monitor::DECODING_KEYFRAMESONDEMAND and !monitor_->hasViewers()))) {
        monitor_->decoder_requires_next_packet = true;
      }

      // Success - packet sent to decoder, queue it for receive later
      monitor_->decoder_queue.push_back(std::move(packet_lock));
      monitor_->packetqueue.increment_it(monitor_->decoder_it, false);
      return true;  // Frame will be received on a future call
    }

    // Packet doesn't need decoding (or already has frame/image)
    Debug(2, "Packet %d doesn't need decoding (mode=%d)", packet->image_index, static_cast<int>(monitor_->decoding));
    monitor_->packetqueue.increment_it(monitor_->decoder_it, !monitor_->decoder_queue.empty());

    // Not decoding this packet is by choice, so don't let zmwatch take the
    // monitor for stalled between keyframes and restart it.
    monitor_->shared_data->last_write_time =
        std::chrono::system_clock::to_time_t(std::chrono::system_clock::now());
  }

  // ===========================================================================
  // PHASE 3: Convert decoded frame to Image
  // ===========================================================================

  {
    // A download only happened if the frame was on the device beforehand, which
    // the return value alone cannot say: it is 1 both for a transfer performed
    // and for one already done. Once transferred, in_frame has no
    // hw_frames_ctx, so this cannot double count.
    const bool was_on_device = packet->in_frame and packet->in_frame->hw_frames_ctx;
    const int transferred = packet->transfer_hwframe(monitor_->mVideoCodecContext);
    // Count the download, not whether we kept the frame afterwards. At the
    // budget transfer_hwframe hands the device frame straight back, so testing
    // hw_frame here would report zero downloads at exactly the moment we are
    // downloading every single frame.
    if (was_on_device and transferred > 0) monitor_->hw_frame_downloads_++;
  }
  // Compare the decoded frame's size with the first keyframe's so the monitor
  // notices a camera that changed resolution (#9266), including codecs like
  // MJPEG whose size cannot be read from a keyframe's headers.
  if (packet->in_frame) {
    monitor_->CheckDecodedSize({packet->in_frame->width, packet->in_frame->height});
  }
  if (packet->in_frame && !packet->image) {
    // Use a pipeline-friendly pixel format. Prefer the decoded frame's native
    // format when Image can represent it with full color (YUV420P, RGB24, RGBA,
    // GRAY8). For formats like YUVJ422P (MJPEG output) where Image only stores
    // the Y-plane and drops chroma, convert to YUV420P instead.
    unsigned int native_colours, native_subpixelorder;
    AVPixelFormat native_fmt = static_cast<AVPixelFormat>(packet->in_frame->format);

    // Formats the Image class can represent with full fidelity
    bool can_passthrough = (native_fmt == AV_PIX_FMT_YUV420P
                         || native_fmt == AV_PIX_FMT_YUVJ420P
                         || native_fmt == AV_PIX_FMT_YUV422P
                         || native_fmt == AV_PIX_FMT_YUVJ422P
                         || native_fmt == AV_PIX_FMT_GRAY8
                         || zm_is_rgb24(native_fmt)
                         || zm_is_rgb32(native_fmt));

    if (can_passthrough && zm_colours_from_pixformat(native_fmt, native_colours, native_subpixelorder)) {
      Debug(1, "Using native frame format %s", av_get_pix_fmt_name(native_fmt));
    } else {
      // Convert to YUV420P — universally supported, compact, encoder-friendly
      Debug(1, "Converting %s to yuv420p for pipeline", av_get_pix_fmt_name(native_fmt));
      native_colours = ZM_COLOUR_GRAY8;
      native_subpixelorder = ZM_SUBPIX_ORDER_YUV420P;
    }

    packet->image = new Image(monitor_->camera_width, monitor_->camera_height, native_colours, native_subpixelorder);

    // Assign uses av_image_copy when source/dest format match (fast path),
    // or sws_scale when actual conversion is needed (e.g. different resolution
    // or pixel format).
    if (!packet->image->Assign(packet->in_frame.get())) {
      delete packet->image;
      packet->image = nullptr;
    }
  }

  // ===========================================================================
  // PHASE 4: Prepare Y-channel image for analysis (if needed)
  // ===========================================================================

  // A packet that was not decoded has no image to prepare
  if (packet->in_frame && (monitor_->shared_data->analysing != Monitor::ANALYSING_NONE)
      && (monitor_->analysis_image == Monitor::ANALYSISIMAGE_YCHANNEL)) {
    Image *y_image = packet->get_y_image();
    if (y_image) {
      if (packet->in_frame->width != monitor_->camera_width || packet->in_frame->height != monitor_->camera_height) {
        y_image->Scale(monitor_->camera_width, monitor_->camera_height);
      }
      monitor_->applyOrientation(y_image);
    } else if (effective_decoding == Monitor::DECODING_ALWAYS) {
      Error("Want to use y-channel, but no in_frame or wrong format");
    }
  }

  // ===========================================================================
  // PHASE 5: Process the RGB image (deinterlace, rotate, privacy, timestamp)
  // ===========================================================================

  if (packet->image) {
    Image *capture_image = packet->image;

    // Deinterlacing
    if (monitor_->deinterlacing_value) {
      if (!monitor_->applyDeinterlacing(packet, capture_image)) {
        packet->decoded = true;
        packet->notify_all();
        return false;
      }
    }

    // Rotation/flip
    monitor_->applyOrientation(capture_image);

    // Privacy masking
    if (monitor_->privacy_bitmask) {
      capture_image->MaskPrivacy(monitor_->privacy_bitmask);
    }

    // Timestamp overlay
    if (config.timestamp_on_capture) {
      monitor_->TimestampImage(capture_image, packet->timestamp);
    }

    monitor_->shared_data->signal = (capture_image and monitor_->signal_check_points) ? monitor_->CheckSignal(capture_image) : true;
  }  // end if have image

  // ===========================================================================
  // PHASE 6: Write to shared memory image buffer
  // ===========================================================================

  unsigned int index = packet->image_index % monitor_->image_buffer_count;

  if (packet->image) {
    Debug(1, "Assigning %s for index %d to %s", packet->image->toString().c_str(), index, monitor_->image_buffer[index]->toString().c_str());
    // Route through WriteShmFrame so image_pixelformats[index] is only
    // published once the bytes actually land in the slot (copy-then-publish).
    monitor_->WriteShmFrame(index, packet->image);
  } else if (packet->in_frame) {
#if AI_IN_DECODE

#if HAVE_QUADRA
    if (monitor_->objectdetection == Monitor::OBJECT_DETECTION_QUADRA) {
      std::pair<int, std::string> results = monitor_->Analyse_Quadra(packet);
    }
#endif
#if HAVE_MX_ACCL_H
    if (monitor_->objectdetection == Monitor::OBJECT_DETECTION_MX_ACCL) {
      std::pair<int, std::string> results = monitor_->Analyse_MxAccl(packet);
    }
#endif
    if (packet->ai_frame) {
      Debug(1, "Assigning ai_frame for index %d", index);
      monitor_->image_pixelformats[index] = monitor_->image_buffer[index]->AVPixFormat(
          static_cast<AVPixelFormat>(packet->ai_frame->format));
      monitor_->image_buffer[index]->Assign(packet->ai_frame.get());
    } else if (packet->ai_image) {
      Debug(1, "Assigning ai_image for index %d", index);
      monitor_->image_pixelformats[index] = monitor_->image_buffer[index]->AVPixFormat(
          static_cast<AVPixelFormat>(packet->ai_frame->format));
      monitor_->image_buffer[index]->Assign(*(packet->ai_image));
    } else {
      if (packet->needs_hw_transfer(monitor_->mVideoCodecContext))
        {
    // A download only happened if the frame was on the device beforehand, which
    // the return value alone cannot say: it is 1 both for a transfer performed
    // and for one already done. Once transferred, in_frame has no
    // hw_frames_ctx, so this cannot double count.
    const bool was_on_device = packet->in_frame and packet->in_frame->hw_frames_ctx;
    const int transferred = packet->transfer_hwframe(monitor_->mVideoCodecContext);
    // Count the download, not whether we kept the frame afterwards. At the
    // budget transfer_hwframe hands the device frame straight back, so testing
    // hw_frame here would report zero downloads at exactly the moment we are
    // downloading every single frame.
    if (was_on_device and transferred > 0) monitor_->hw_frame_downloads_++;
  }
      monitor_->image_pixelformats[index] = monitor_->image_buffer[index]->AVPixFormat(
          static_cast<AVPixelFormat>(packet->in_frame->format));
      monitor_->image_buffer[index]->Assign(packet->in_frame.get());
    }
#endif // AI_IN_DECODE
    if (packet->needs_hw_transfer(monitor_->mVideoCodecContext))
      {
    // A download only happened if the frame was on the device beforehand, which
    // the return value alone cannot say: it is 1 both for a transfer performed
    // and for one already done. Once transferred, in_frame has no
    // hw_frames_ctx, so this cannot double count.
    const bool was_on_device = packet->in_frame and packet->in_frame->hw_frames_ctx;
    const int transferred = packet->transfer_hwframe(monitor_->mVideoCodecContext);
    // Count the download, not whether we kept the frame afterwards. At the
    // budget transfer_hwframe hands the device frame straight back, so testing
    // hw_frame here would report zero downloads at exactly the moment we are
    // downloading every single frame.
    if (was_on_device and transferred > 0) monitor_->hw_frame_downloads_++;
  }
  }

  // Update shared memory timestamps - do this for BOTH packet->image and packet->in_frame cases
  if (packet->image || packet->in_frame) {
    monitor_->shared_timestamps[index] = zm::chrono::duration_cast<timeval>(packet->timestamp.time_since_epoch());
    monitor_->shared_data->last_decoder_index = index;
    monitor_->shared_data->decoder_image_count++;
    SystemTimePoint now = std::chrono::system_clock::now();
    monitor_->shared_data->last_write_time = std::chrono::system_clock::to_time_t(now);
    if (now - packet->timestamp > Seconds(static_cast<int>(config.watch_max_delay))) {
      Warning("Decoding is not keeping up. We are %.2f seconds behind capture.",
          FPSeconds(now - packet->timestamp).count());
    }
    Debug(1, "Setting last_write_time to %s", SystemTimePointToString(now).c_str());
  }

  packet->decoded = true;
  packet->notify_all();
  return 1;
}  // end DecoderThread::Decode()
