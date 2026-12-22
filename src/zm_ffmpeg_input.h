#ifndef ZM_FFMPEG_INPUT_H
#define ZM_FFMPEG_INPUT_H

#include "zm_define.h"
#include "zm_ffmpeg.h"
#include "zm_ffmpeg_decoder.h"
#include "zm_time.h"

#include <string>
#include <vector>

extern "C" {
#include <libavformat/avformat.h>
#include <libavformat/avio.h>
#include <libavcodec/avcodec.h>
}

class FFmpeg_Input {

 public:
  FFmpeg_Input();
  ~FFmpeg_Input();

  // hwaccel_name/hwaccel_device are passed to the video decoder: "" (the
  // default) decodes in software, "auto" probes, and anything else is a
  // comma-separated priority list of device types. Audio always decodes in
  // software. An unusable hwaccel falls back to software transparently.
  int Open(const char *filename,
           const std::string &hwaccel_name = std::string(),
           const std::string &hwaccel_device = std::string());
  int Open(
    const AVStream *,
    const AVCodecContext *,
    const AVStream *,
    const AVCodecContext *);
  int Close();
  // WARNING: Returned pointer is invalidated by subsequent get_frame() calls
  AVFrame *get_frame(int stream_id=-1);
  // WARNING: Returned pointer is invalidated by subsequent get_frame() calls
  AVFrame *get_frame(int stream_id, double at);
  int get_video_stream_id() const {
    return video_stream_id;
  }
  int get_audio_stream_id() const {
    return audio_stream_id;
  }
  AVStream *get_video_stream() {
    return ( video_stream_id >= 0 ) ? input_format_context->streams[video_stream_id] : nullptr;
  }
  AVStream *get_audio_stream() {
    return ( audio_stream_id >= 0 ) ? input_format_context->streams[audio_stream_id] : nullptr;
  }
  AVFormatContext *get_format_context() { return input_format_context; };
  AVCodecContext *get_video_codec_context() { return ( video_stream_id >= 0 ) ? streams[video_stream_id].decoder.context() : nullptr; };
  AVCodecContext *get_audio_codec_context() { return ( audio_stream_id >= 0 ) ? streams[audio_stream_id].decoder.context() : nullptr; };

 private:
  struct Stream {
    FFmpeg_Decoder decoder;
    bool drained = false;
  };

  static int InterruptCallback(void *opaque);
  // The open decoder for a stream, or nullptr if it has none
  FFmpeg_Decoder *Decoder(int stream_id);

  // The interrupt callback gives Open() ten seconds; reads are not timed.
  bool opening = false;
  TimePoint open_start;

  std::vector<Stream> streams;
  int video_stream_id;
  int audio_stream_id;
  AVFormatContext *input_format_context;
  av_frame_ptr frame;
  int64_t last_seek_request;
};

#endif
