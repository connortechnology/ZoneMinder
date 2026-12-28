/*
 * ZoneMinder FFMPEG Interface, $Date$, $Revision$
 * Copyright (C) 2001-2008 Philip Coombes
 *
 * This program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public License
 * as published by the Free Software Foundation; either version 2
 * of the License, or (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program; if not, write to the Free Software
 * Foundation, Inc., 51 Franklin Street, Fifth Floor, Boston, MA 02110-1301 USA.
*/

#ifndef ZM_FFMPEG_H
#define ZM_FFMPEG_H

#include "zm_config.h"
#include "zm_define.h"
#include "zm_logger.h"

#include <vector>
#include <cstdint>
#include <list>
#include <memory>
#include <string>
#include <vector>

extern "C" {
#include <libswresample/swresample.h>

// AVUTIL
#include <libavutil/avassert.h>
#include <libavutil/avutil.h>
#include <libavutil/base64.h>
#include <libavutil/mathematics.h>
#include <libavutil/avstring.h>
#include <libavutil/audio_fifo.h>
#include <libavutil/imgutils.h>
#include <libavutil/opt.h>
#if HAVE_LIBAVUTIL_HWCONTEXT_H
#include <libavutil/hwcontext.h>
#endif

#ifdef HAVE_QUADRA
#include <ni_device_api.h>
#endif

  /* LIBAVUTIL_VERSION_CHECK checks for the right version of libav and FFmpeg
   * The original source is vlc (in modules/codec/avcodec/avcommon_compat.h)
   * a is the major version
   * b and c the minor and micro versions of libav
   * d and e the minor and micro versions of FFmpeg */
#define LIBAVUTIL_VERSION_CHECK(a, b, c, d, e) \
    ( (LIBAVUTIL_VERSION_MICRO <  100 && LIBAVUTIL_VERSION_INT >= AV_VERSION_INT(a, b, c) ) || \
      (LIBAVUTIL_VERSION_MICRO >= 100 && LIBAVUTIL_VERSION_INT >= AV_VERSION_INT(a, d, e) ) )

#define _AVPIXELFORMAT AVPixelFormat

// AVCODEC
#include <libavcodec/avcodec.h>

  /*
   * LIBAVCODEC_VERSION_CHECK checks for the right version of libav and FFmpeg
   * The original source is vlc (in modules/codec/avcodec/avcommon_compat.h)
   * a is the major version
   * b and c the minor and micro versions of libav
   * d and e the minor and micro versions of FFmpeg */
#define LIBAVCODEC_VERSION_CHECK(a, b, c, d, e) \
    ( (LIBAVCODEC_VERSION_MICRO <  100 && LIBAVCODEC_VERSION_INT >= AV_VERSION_INT(a, b, c) ) || \
      (LIBAVCODEC_VERSION_MICRO >= 100 && LIBAVCODEC_VERSION_INT >= AV_VERSION_INT(a, d, e) ) )

#define _AVCODECID AVCodecID

// AVFORMAT
#include <libavformat/avformat.h>

  /* LIBAVFORMAT_VERSION_CHECK checks for the right version of libav and FFmpeg
   * The original source is vlc (in modules/codec/avcodec/avcommon_compat.h)
   * a is the major version
   * b and c the minor and micro versions of libav
   * d and e the minor and micro versions of FFmpeg */
#define LIBAVFORMAT_VERSION_CHECK(a, b, c, d, e) \
    ( (LIBAVFORMAT_VERSION_MICRO <  100 && LIBAVFORMAT_VERSION_INT >= AV_VERSION_INT(a, b, c) ) || \
      (LIBAVFORMAT_VERSION_MICRO >= 100 && LIBAVFORMAT_VERSION_INT >= AV_VERSION_INT(a, d, e) ) )

// SWSCALE
#include <libswscale/swscale.h>

  /* LIBSWSCALE_VERSION_CHECK checks for the right version of libav and FFmpeg
   * a is the major version
   * b and c the minor and micro versions of libav
   * d and e the minor and micro versions of FFmpeg */
#define LIBSWSCALE_VERSION_CHECK(a, b, c, d, e) \
    ( (LIBSWSCALE_VERSION_MICRO <  100 && LIBSWSCALE_VERSION_INT >= AV_VERSION_INT(a, b, c) ) || \
      (LIBSWSCALE_VERSION_MICRO >= 100 && LIBSWSCALE_VERSION_INT >= AV_VERSION_INT(a, d, e) ) )

}

// Rate limiting for the libav log callback. libavcodec can report the same
// complaint (e.g. an SEI message the parser dislikes) once per frame at
// AV_LOG_ERROR, which ZoneMinder maps to Warning -- a database insert per
// frame, indefinitely, for something that changes nothing. Count the repeats
// and print one line an interval instead.
struct AvLogRepeat {
  struct Entry {
    std::string message;
    int level = 0;
    int64_t last_logged_us = 0;
    // Updated on every occurrence, printed or not; eviction goes by this.
    int64_t last_seen_us = 0;
    uint64_t suppressed = 0;
  };
  // Each distinct message is tracked separately, not just the previous one. A
  // decoder complaining about a stream cycles through variants -- one camera
  // alternates between three SEI sizes -- and remembering only the last message
  // suppresses none of them, because every message differs from the one before.
  //
  // Bounded, and the entry seen longest ago is evicted when full, so a source
  // that emits endlessly varying text costs a fixed amount and simply stops
  // being limited rather than growing without end, while a message that keeps
  // repeating stays tracked.
  std::vector<Entry> recent;
};

// How many distinct messages are tracked before the oldest is evicted.
constexpr size_t kAvLogRepeatTracked = 32;

// Whether to print this message now. suppressed_out receives how many messages
// were dropped since the last print, so the caller can say so.
// level is the ZoneMinder level the message is logged at: the same text at
// another level is tracked separately, since it can go to other sinks.
bool av_log_should_print(AvLogRepeat &state, const std::string &message, int level,
                         int64_t now_us, int64_t interval_us,
                         uint64_t *suppressed_out);

// Whether a message at this ZM level is a candidate for repeat suppression,
// given the logger's configured database and file thresholds. FATAL/PANIC are
// never suppressed (logPrint turns them into process termination) and debug is
// never suppressed (so trace sequences stay intact); anything else is limited
// only when it reaches a persistent sink (database or file).
bool av_log_level_rate_limited(int log_level, int database_level, int file_level);

/* A single function to initialize ffmpeg, to avoid multiple initializations */
void FFMPEGInit();
bool zm_load_avdevice();
void FFMPEGDeInit();

enum _AVPIXELFORMAT GetFFMPEGPixelFormat(unsigned int p_colours, unsigned p_subpixelorder);

/*
 * Some versions of libav does not contain this definition.
 */
#ifndef AV_ERROR_MAX_STRING_SIZE
#define AV_ERROR_MAX_STRING_SIZE 64
#endif

/*
 * C++ friendly version of av_err2str taken from http://libav-users.943685.n4.nabble.com/Libav-user-g-4-7-2-fails-to-compile-av-err2str-td4656417.html.
 * Newer g++ versions fail with "error: taking address of temporary array" when using native libav version.
 */
inline static const std::string av_make_error_string(int errnum) {
  static char errbuf[AV_ERROR_MAX_STRING_SIZE];
  av_strerror(errnum, errbuf, AV_ERROR_MAX_STRING_SIZE);
  return (std::string)errbuf;
}

#undef av_err2str
#define av_err2str(errnum) av_make_error_string(errnum).c_str()

#ifndef av_rescale_delta
/**
 * Rescale a timestamp while preserving known durations.
 */
int64_t av_rescale_delta(AVRational in_tb, int64_t in_ts,  AVRational fs_tb, int duration, int64_t *last, AVRational out_tb);
#endif

#ifndef av_clip64
/**
 * Clip a signed 64bit integer value into the amin-amax range.
 * @param a value to clip
 * @param amin minimum value of the clip range
 * @param amax maximum value of the clip range
 * @return clipped value
 */
static av_always_inline av_const int64_t av_clip64_c(int64_t a, int64_t amin, int64_t amax) {
  if      (a < amin) return amin;
  else if (a > amax) return amax;
  else               return a;
}

#define av_clip64        av_clip64_c
#endif

void zm_dump_stream(AVStream *st);
void zm_dump_stream_format(AVFormatContext *ic, int i, int index, int is_output);
void zm_dump_codec(const AVCodecContext *codec);
void zm_dump_codecpar(const AVCodecParameters *par);
const std::string get_codecpar_string(const AVCodecParameters *par);
void zm_clear_incompatible_codec_tag(const AVOutputFormat *format, AVCodecParameters *par);

#if LIBAVUTIL_VERSION_CHECK(57, 28, 100, 28, 0)
#define zm_dump_frame(frame, text) Debug(1, "%s: format %d %s sample_rate %" PRIu32 " nb_samples %d" \
      " layout %" PRIu64 " pts %" PRId64, \
      text, \
      frame->format, \
      av_get_sample_fmt_name((AVSampleFormat)frame->format), \
      frame->sample_rate, \
      frame->nb_samples, \
      frame->ch_layout.u.mask, \
      frame->pts \
      );
#else
#define zm_dump_frame(frame, text) Debug(1, "%s: format %d %s sample_rate %" PRIu32 " nb_samples %d" \
      " layout %" PRIu64 " pts %" PRId64, \
      text, \
      frame->format, \
      av_get_sample_fmt_name((AVSampleFormat)frame->format), \
      frame->sample_rate, \
      frame->nb_samples, \
      frame->channel_layout, \
      frame->pts \
      );
#endif

#if LIBAVUTIL_VERSION_CHECK(58, 7, 100, 7, 0)
#define zm_dump_video_frame(frame, text) Debug(1, "%s: format %d %s %dx%d linesize:%dx%dx%dx%d data:%p,%p,%p,%p buf[0].size %zu, buf[1].size %zu, pts: %" PRId64 " keyframe: %d", \
      text, \
      frame->format, \
      av_get_pix_fmt_name((AVPixelFormat)frame->format), \
      frame->width, \
      frame->height, \
      frame->linesize[0], frame->linesize[1], \
      frame->linesize[2], frame->linesize[3], \
      frame->data[0], frame->data[1], \
      frame->data[2], frame->data[3], \
      (frame->buf[0] ? frame->buf[0]->size : 0), \
      (frame->buf[1] ? frame->buf[1]->size : 0), \
      frame->pts, \
      frame->flags & AV_FRAME_FLAG_KEY \
      );
#else
#define zm_dump_video_frame(frame, text) Debug(1, "%s: format %d %s %dx%d linesize:%dx%d pts: %" PRId64 " keyframe: %d", \
      text, \
      frame->format, \
      av_get_pix_fmt_name((AVPixelFormat)frame->format), \
      frame->width, \
      frame->height, \
      frame->linesize[0], frame->linesize[1], \
      frame->pts, \
      frame->key_frame \
      );
#endif

# define AV_PACKET_DURATION_FMT PRId64

#define CODEC_TYPE(stream) stream->codecpar->codec_type
#define CODEC(stream) stream->codecpar

#ifndef DBG_OFF
# define ZM_DUMP_PACKET(pkt, text) \
  if (pkt) { Debug(2, "%s: pts: %" PRId64 ", dts: %" PRId64 \
    ", size: %d, stream_index: %d, flags: %04x, keyframe: %d pos: %" PRId64 ", duration: %" AV_PACKET_DURATION_FMT, \
    text,\
    pkt->pts,\
    pkt->dts,\
    pkt->size,\
    pkt->stream_index,\
    pkt->flags,\
    pkt->flags & AV_PKT_FLAG_KEY,\
    pkt->pos,\
    pkt->duration); } else { \
    Error("Null packet send to ZM_DUMP_PACKET"); \
  }

# define ZM_DUMP_STREAM_PACKET(stream, pkt, text) \
  if (logDebugging()) { \
    double pts_time = static_cast<double>(av_rescale_q(pkt->pts, stream->time_base, AV_TIME_BASE_Q)) / AV_TIME_BASE; \
    \
    Debug(2, "%s: pts: %" PRId64 " * %u/%u=%f, dts: %" PRId64 \
      ", size: %d, stream_index: %d, %s flags: %04x, keyframe(%d) pos: %" PRId64", duration: %" AV_PACKET_DURATION_FMT, \
      text, \
      pkt->pts, \
      stream->time_base.num, \
      stream->time_base.den, \
      pts_time, \
      pkt->dts, \
      pkt->size, \
      pkt->stream_index, \
      av_get_media_type_string(CODEC_TYPE(stream)), \
      pkt->flags, \
      pkt->flags & AV_PKT_FLAG_KEY, \
      pkt->pos, \
    pkt->duration); \
  }

#else
# define ZM_DUMP_PACKET(pkt, text)
# define ZM_DUMP_STREAM_PACKET(stream, pkt, text)
#endif

#define zm_av_packet_unref(packet) av_packet_unref(packet)
#define zm_av_packet_ref(dst, src) av_packet_ref(dst, src)

int check_sample_fmt(const AVCodec *codec, enum AVSampleFormat sample_fmt);
enum AVPixelFormat fix_deprecated_pix_fmt(enum AVPixelFormat );
bool pix_fmt_is_jpeg_range(enum AVPixelFormat );
// Correct swscale's default limited-range assumption when either end of the
// conversion was a full-range JPEG (YUVJ*) format. Call after (re)creating the
// context, passing the ORIGINAL pre-fix_deprecated_pix_fmt formats. Both ends
// matter: the deprecated formats must be fixed up before they reach
// sws_getCachedContext(), because swscale rewrites them inside the context and
// the cache lookup then never matches, rebuilding the context on every frame.
void zm_sws_set_ranges(struct SwsContext *ctx,
                       enum AVPixelFormat original_src_fmt,
                       enum AVPixelFormat original_dst_fmt);

// Return a plausible framerate for `stream`. Prefers r_frame_rate, falls
// back to avg_frame_rate. ffmpeg falls back to 1/time_base when it can't
// sample a real frame interval (e.g. 90000/1 for RTSP/MPEG), which trips
// encoder validation downstream — implausible values (>240 fps, <=0)
// are rejected and {0, 1} is returned to signal "unknown".
AVRational get_sane_framerate(const AVStream *stream);
// Sets rtsp_transport from a monitor's Method ("rtpRtsp" -> tcp, ...) when url
// is RTSP. Returns false for an unknown method; other URLs are left alone.
bool SetRtspTransport(AVDictionary **opts, const std::string &url, const std::string &method);

// The camera's wall clock time for this packet, in microseconds since the
// Unix epoch, or 0 if it has none. FFmpeg's RTP reader attaches it
// (AV_PKT_DATA_PRFT) once the stream's first RTCP sender report is in.
int64_t PacketCameraTimeUs(const AVPacket *packet);

bool is_video_stream(const AVStream *);
bool is_audio_stream(const AVStream *);
bool is_video_context(const AVCodec *);
bool is_audio_context(const AVCodec *);

int zm_receive_packet(AVCodecContext *context, AVPacket &packet);

int zm_send_packet_receive_frame(AVCodecContext *context, AVFrame *frame, AVPacket &packet);
int zm_send_frame_receive_packet(AVCodecContext *context, AVFrame *frame, AVPacket &packet);

void zm_packet_copy_rescale_ts(const AVPacket *ipkt, AVPacket *opkt, const AVRational src_tb, const AVRational dst_tb);

int zm_resample_audio(SwrContext *resample_ctx, AVFrame *in_frame, AVFrame *out_frame);
int zm_resample_get_delay(SwrContext *resample_ctx, int time_base);

int zm_add_samples_to_fifo(AVAudioFifo *fifo, AVFrame *frame);
int zm_get_samples_from_fifo(AVAudioFifo *fifo, AVFrame *frame);

struct zm_free_av_packet {
  void operator()(AVPacket *pkt) const {
    av_packet_free(&pkt);
  }
};

using av_packet_ptr = std::unique_ptr<AVPacket, zm_free_av_packet>;

struct av_packet_guard {
  av_packet_guard() : packet{nullptr} {
  }
  explicit av_packet_guard(const av_packet_ptr& p) : packet{p.get()} {
  }
  explicit av_packet_guard(AVPacket *p) : packet{p} {
  }
  ~av_packet_guard() {
    if (packet)
      av_packet_unref(packet);
  }

  void acquire(const av_packet_ptr& p) {
    packet = p.get();
  }
  void acquire(AVPacket *p) {
    packet = p;
  }
  void release() {
    packet = nullptr;
  }

 private:
  AVPacket *packet;
};


struct zm_free_av_frame {
  void operator()(AVFrame *frame) const {
   //Debug(1, "Freeing frame at %p", frame);
    //Debug(1, "Freeing frame at %p", frame->data);

    if (!frame) return;
#ifdef HAVE_QUADRA
    if (frame->data[3] and frame->hw_frames_ctx) {
        niFrameSurface1_t *fs = (niFrameSurface1_t *) frame->data[3];
        Debug(1, "*** Free buf id %d ref count(%d) is_writeable(%d) ***",
            fs->ui16FrameIdx, 
            av_buffer_get_ref_count(frame->buf[0]),
            av_frame_is_writable(frame));
    }
#endif
    av_frame_free(&frame);
  }
};

using av_frame_ptr = std::unique_ptr<AVFrame, zm_free_av_frame>;

// Device-frame accounting.
//
// A decoded hardware frame keeps a slot in the decoder's frame pool for as long
// as we hold it. Hold too many at once and the decoder stalls waiting for a free
// slot, or -- on cards that recycle aggressively -- the frame we still point at
// is reused underneath us and the download fails with AVERROR_EXTERNAL. The
// number of frames we are pinning is therefore the quantity worth watching, and
// it is not something ffmpeg will tell us: the decode-side pool is sized
// internally from the codec DPB, so there is no pool constant of ours to read.
//
// Frames are acquired at exactly one place (ZMPacket::transfer_hwframe) but
// released at several, plus whenever a packet is destroyed. Counting at the
// release call sites means one missed site silently biases the gauge, so the
// decrement rides on the deleter instead and cannot be forgotten. The increment
// stays explicit, in adopt_device_frame(), because there is only the one site.
//
// The gauge is process-wide rather than per-monitor: ZMPacket has no monitor
// back-pointer, and card memory is a card-wide resource anyway. One zmc usually
// serves one monitor; where it serves several (local devices sharing a /dev
// node) the figure aggregates them, which is what a card-level budget wants.
//
// It counts owning pointers, NOT AVBuffer references, so read it as a lower
// bound on card occupancy. VideoStore::writePacket takes an extra av_frame_ref
// on the same device buffer to hand it to the encoder, and that reference keeps
// the pool slot alive after the packet has dropped its own pointer. Shortening
// that overlap is separate work; until then a frame can still be resident with
// the gauge already back at zero.
void zm_device_frame_acquired();
void zm_device_frame_released();
unsigned int zm_device_frames_in_flight();
unsigned int zm_device_frames_high_water();

// Budgeting.
//
// Holding a decoded frame on the card is what makes an all-GPU path possible,
// but the pool is finite and we do not get to see its size. So cap how many we
// will pin at once and, above the cap, give one back: drop our pointer to the
// device frame and carry on from the software copy that transfer_hwframe has
// already produced. Nothing is lost -- the encoder re-uploads and AI inference
// runs on the software frame -- we only forfeit the saving for those frames.
// That is the graceful part: degrade the optimisation, never the recording.
//
// Shedding uses hysteresis. Releasing a frame drops us straight back under the
// cap, so a bare "at or above" test would shed one frame, stop, shed the next,
// and oscillate across the boundary forever. Instead, once shedding starts it
// continues until occupancy falls to the low-water mark, so the pipeline gets
// real headroom back before it starts pinning frames again.
unsigned int zm_device_frame_budget();
// Reads one integer out of an xcoder-params string, as the decoder options
// carry it: "out=hw:maxExtraHwFrameCnt=20:extendPoolSize=32", optionally
// wrapped in quotes. Returns -1 when the key is absent or not an integer,
// since every parameter it is used for is non-negative.
int xcoder_param_int(const std::string &xcoder_params, const std::string &key);
void zm_set_device_frame_budget(unsigned int budget);

// Whether this frame should be handed back rather than held. Call once per
// decision: it advances the hysteresis state and counts the shed.
bool zm_device_frame_should_shed();

// How many frames we have given back, and whether we are shedding right now.
uint64_t zm_device_frames_shed();
bool zm_device_frames_shedding();

struct zm_free_device_av_frame {
  // Whether this pointer's frame was counted into the gauge. A pointer built
  // directly -- device_frame_ptr{frame} -- leaves this false and so neither
  // counts nor discounts; only adopt_device_frame() sets it.
  //
  // The deleter used to decrement unconditionally, which made the direct form
  // silently destructive: it skipped the increment but still decremented, and
  // one such pointer underflowed the unsigned gauge and left every later
  // reading wrong. tests/zm_packet.cpp did exactly that, and the damage landed
  // on an unrelated test rather than on the one that caused it.
  bool counted = false;

  void operator()(AVFrame *frame) const {
    if (!frame) return;
    if (counted) zm_device_frame_released();
    zm_free_av_frame{}(frame);
  }
};

// A hardware frame whose lifetime is counted against the device-frame gauge.
using device_frame_ptr = std::unique_ptr<AVFrame, zm_free_device_av_frame>;

// Take ownership of a decoded hardware frame, counting it as in flight. Moving
// out of an av_frame_ptr rather than accepting a raw pointer keeps the transfer
// of ownership explicit at the call site.
inline device_frame_ptr adopt_device_frame(av_frame_ptr frame) {
  if (!frame) return device_frame_ptr{};
  zm_device_frame_acquired();
  return device_frame_ptr{frame.release(), zm_free_device_av_frame{true}};
}

struct CodecData {
  const AVCodecID codec_id;
  const char *codec_codec;
  const char *codec_name;
  const enum AVPixelFormat sw_pix_fmt;
  const enum AVPixelFormat hw_pix_fmt;
#if HAVE_LIBAVUTIL_HWCONTEXT_H && LIBAVCODEC_VERSION_CHECK(57, 107, 0, 107, 0)
  const AVHWDeviceType hwdevice_type;
#endif
  const char *hwdevice_default;
  const char *options_defaults;
};
std::list<const CodecData*> get_encoder_data(const std::string & wanted_codec, const std::string &wanted_coder) ;
std::list<const CodecData*> get_decoder_data(int wanted_codec, const std::string &wanted_coder) ;
// When none of the preferred decoders in dec_codecs are usable, fall back to
// whatever decoder this ffmpeg build actually provides for codecpar->codec_id.
// Returns an opened AVCodecContext (caller frees with avcodec_free_context) or
// nullptr. When non-null, *codec_out receives the chosen AVCodec.
AVCodecContext *open_fallback_decoder(const AVCodecParameters *codecpar, const AVCodec **codec_out = nullptr);
// share_frames_ctx: the decoder's frame pool, when there is one. If it matches
// what the encoder wants, the encoder is pointed at that pool instead of
// getting one of its own, so a decoded frame can go straight to the encoder.
// Handing an encoder a surface from a pool it does not own does NOT work --
// it encodes black without reporting an error -- so sharing the pool is the
// only way to avoid the download/upload round trip.
int setup_hwaccel(AVCodecContext *codec_ctx, const CodecData *codec_data,AVBufferRef * &hw_device_ctx, const std::string &device, int width, int height, AVBufferRef *share_frames_ctx = nullptr);

// The decoder pool to offer setup_hwaccel, or nullptr when the encoder has to
// own its own.
//
// Sharing only pays when the frames we hand the encoder ARE the decoded device
// frames. Where the pipeline rewrites a frame in software first, every frame
// takes the upload path in writeVideoFramePacket instead -- and
// av_hwframe_get_buffer() against a pool the decoder owns fails with EINVAL,
// which latches video_encoder_failed and ends recording for that event. There
// is no second pool to fall back on: a codec context has one hw_frames_ctx, and
// handing an encoder a surface from any other pool encodes black without
// reporting an error. So when frames get rewritten, the encoder must allocate.
AVBufferRef *encoder_share_pool(AVBufferRef *decoder_pool, bool software_frames_expected);

// Whether anything in the pipeline may hand the encoder a frame it has to
// upload, rather than one already sitting on the device.
//
// Two things do. Object detection draws its boxes onto a downloaded copy and
// that copy is what gets encoded, so such a monitor never encodes a device
// frame at all. And at the device frame budget transfer_hwframe releases
// hw_frame and the pipeline carries on from the software copy, which can start
// happening at any moment on a monitor that was feeding the encoder device
// frames a second earlier. The budget is the only part of that knowable when
// the encoder is opened, so a configured budget counts as "expected" even while
// nothing is being shed; a budget of zero disables shedding entirely.
bool software_frames_expected(bool object_detection_enabled, unsigned int device_frame_budget);

// Records which card this daemon's device frames are on, for the shed report.
// -1 when it is not known, or when the daemon spans more than one card.
void zm_set_device_frame_card(int card);

// Whether a shedding episode is due to be reported. A monitor at its cap
// re-enters shedding several times a second, so the message is put on a timer
// rather than tied to the latch; last_report_us of 0 means nothing has been
// reported yet in this process.
bool shed_report_due(int64_t now_us, int64_t last_report_us, int64_t interval_us);

// The process-wide device frame budget for a daemon serving these monitors.
//
// The gauge counts the process, and zmc is normally one process per monitor, so
// this is usually just that monitor's figure. An entry of -1 means the monitor
// has no override and takes the global budget; 0 asks for no cap and disables
// it for the process, there being only the one gauge to disable.
//
// Where one daemon serves several monitors the budgets are NOT added. It is
// common to have more than one card in a server, the gauge has no card
// dimension, and which card a monitor lands on is not known until it has
// decoded a frame -- long after this is resolved. Adding them would let the
// monitors on one card pin the whole combined figure on that card alone. The
// smallest is used instead, which no card can exceed, at the cost of
// under-provisioning a daemon whose monitors do share a card.
unsigned int effective_device_frame_budget(const std::vector<int> &monitor_budgets,
                                           unsigned int global_budget);

// What a monitor does with a decoded frame, for deciding whether keeping it on
// the card can pay for itself.
struct MonitorFrameUse {
  bool encodes;   // hands a device frame straight to an encoder
  bool detects;   // runs object detection, which reads the device frame
};

// Whether keeping decoded frames on the card can pay for itself here. Either
// use is enough on its own: object detection reads packet->hw_frame for
// inference and for the drawbox and drawtext filters, so a monitor that
// records by passthrough and runs AI needs them just as much as one that
// encodes. Releasing them under it would break detection outright.
bool device_frames_worth_holding(const std::vector<MonitorFrameUse> &monitors);

// Whether the frames we may hold would leave the decoder short.
// maxExtraHwFrameCnt caps the frames a decoder session may hold *beyond* its
// own working set, so holding exactly that many still leaves the session what
// it needs; only holding more than that starves it. A cap below zero means the
// monitor's Options do not set one, so libxcoder's default of 255 applies and
// nothing here can exceed it.
bool device_budget_starves_decoder(unsigned int budget, int max_extra_hw_frame_cnt);

// Whether a decode average is far enough over its frame budget to be worth
// saying so. The average is an EMA and the budget comes from a smoothed
// capture rate, so the two agree only to within a few percent and a bare
// comparison fires on noise: of 19286 of these on one monitor in a day, 29%
// were under a tenth over budget, and their decoder queue averaged 3.7 frames
// -- nothing was accumulating. Past a tenth the queue does start to build,
// averaging 8.4 frames, and past half it averages 16.
bool decode_rate_worth_reporting(double avg_send_us, double budget_us);

// Whether the analysis thread should pace itself to the capture rate rather
// than running flat out. Pacing stops the analyser lapping the streamers
// reading its ring buffer, so it is the normal state; it is given up only to
// work through a real backlog.
//
// The decoder being frames ahead is one kind of backlog. Packets arriving
// seconds stale is another, and the frame counts cannot see it: when the
// decoder is itself behind real time both counters advance together, the gap
// stays small, and pacing holds the lag open indefinitely. Measured on a 4K
// monitor, analysis ran at 11.8/s against 15fps capture for 75 seconds after
// an alarm, filling a 300-packet queue and dropping three GOPs.
bool analysis_should_pace(int decoder_lag, int burst_lag, int64_t packet_age_us,
                          int64_t stale_after_us, bool catching_up);

// Two thresholds rather than one, because a lag that settles on the threshold
// crosses it constantly: m4 sat at 2.00 to 2.10s and flipped state 2.4 times a
// second. Start catching up when the lag passes stale_after_us, and keep going
// until it is back under half of that.
inline int64_t analysis_caught_up_us(int64_t stale_after_us) { return stale_after_us / 2; }

// Tells the gauge whether anything in this process will use a device frame.
// When nothing will, frames are released as soon as they are decoded and that
// is normal operation rather than a shortfall, so it is not reported.
void zm_set_device_frames_used(bool used);

// What one frame costs in card memory. The pool reserves this per slot, so it
// is the unit a memory budget has to be written in -- a frame count means
// different things at 720p and at 4K.
int64_t hw_frame_bytes(AVPixelFormat sw_format, int width, int height);

// A hardware frame pool: how many slots it has and what they cost.
//
// This is the figure the device frame budget has been guessed at all along.
// pool_size is the ceiling on how many frames anything may pin at once, since
// pinning more than the pool holds leaves the decoder waiting for a slot, and
// ffmpeg has known it the whole time -- it sizes the decode pool internally
// from the codec DPB and records it here.
struct HwPoolInfo {
  int pool_size = 0;   // 0 when the pool was created to grow on demand
  int width = 0;
  int height = 0;
  AVPixelFormat sw_format = AV_PIX_FMT_NONE;
  int64_t frame_bytes = 0;
  int64_t pool_bytes = 0;  // pool_size * frame_bytes
};

// Reads a frames context. Returns a zeroed HwPoolInfo when there is no pool.
HwPoolInfo describe_hw_pool(const AVBufferRef *frames_ctx);

// One line for logging. Sizes that were not reported print as "?".
std::string describe_hw_pool_line(const HwPoolInfo &info);

#ifdef HAVE_QUADRA
int ni_get_cardno(const AVCodecContext *ctx);
#endif
// Like av_dict_parse_string() with "=" between key and value, but an entry with
// no '=' or no value is skipped with a warning. av_dict_parse_string() would
// otherwise make it the front of the next entry's key (or take the next entry
// as its value), silently dropping that option. When separators include '#',
// a '#' starts a comment that runs to the end of the line.
int zm_parse_options(AVDictionary **pm, const std::string &options, const char *separators);
// Reads a non-negative number the way ffmpeg options do, so "2M" and "500k"
// work. Returns false, leaving out untouched, for anything else.
bool zm_parse_option_number(const char *text, uint64_t &out);
int libjpeg_to_ffmpeg_qv(int libjpeg_quality);

// The jpeg encoder that can take a frame from this device without downloading
// it, or nullptr when there is not one worth using.
//
// NetInt Quadra is deliberately absent even though jpeg_ni_quadra_enc exists:
// it puts far more load on the card than the jpegs are worth, which is why the
// row for it in the encoder table stays commented out. Keeping the decision
// here rather than in the encoder table means the video encoder's codec
// selection is unaffected by what we do for jpegs.
const char *hw_jpeg_encoder_name(enum AVHWDeviceType device_type);
enum AVPixelFormat get_hw_format(AVCodecContext *ctx, const enum AVPixelFormat *pix_fmts);

// The hwaccel device types a DecoderHWAccelName asks for, in the order they
// should be tried.
//
// "auto" means every type this libavutil was built with, so the caller probes
// them and takes the first the decoder supports and whose device opens.
// Anything else is a comma-separated priority list; a single name is the
// one-element case. Unknown names are dropped with a warning rather than
// failing the lot, so one typo in a list does not cost the working entries.
// An empty name yields nothing, which the caller reads as "no hwaccel asked
// for".
std::vector<enum AVHWDeviceType> hwaccel_candidate_types(const std::string &hwaccel_name);

// Open a decoder for a video stream, with hardware acceleration if one was
// asked for and can be had.
//
// hw_pix_fmt is taken by reference because the returned context points at it:
// get_hw_format reads it back through ctx->opaque every time libavcodec picks
// a format. Whatever the caller passes must therefore outlive the context, and
// must not be a temporary or a local that goes out of scope first.
//
// hw_device_ctx receives the device the caller must unref once the context is
// gone. label names the source in error messages. Returns nullptr if no
// decoder could be opened at all.
AVCodecContext *open_video_decoder(
    AVStream *stream,
    const std::string &decoder_name,
    const std::string &hwaccel_name,
    const std::string &hwaccel_device,
    const std::string &options,
    const std::string &label,
    AVPixelFormat &hw_pix_fmt,
    AVBufferRef *&hw_device_ctx);

// The same, for a caller that has codec parameters and no AVStream, such as a
// sink on a relay. framerate goes on the context as given. pkt_timebase is the
// time base of the packets that will be sent, and is set when it is not 0.
//
// FFmpeg_Decoder wraps this and owns what it returns; prefer that.
AVCodecContext *open_video_decoder(
    const AVCodecParameters *codecpar,
    AVRational framerate,
    AVRational pkt_timebase,
    const std::string &decoder_name,
    const std::string &hwaccel_name,
    const std::string &hwaccel_device,
    const std::string &options,
    const std::string &label,
    AVPixelFormat &hw_pix_fmt,
    AVBufferRef *&hw_device_ctx);

#endif // ZM_FFMPEG_H
