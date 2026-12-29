#ifndef ZM_DECODER_THREAD_H
#define ZM_DECODER_THREAD_H

#include <atomic>
#include <memory>
#include <thread>

class Monitor;

class DecoderThread {
 public:
  // start=false constructs the thread object without launching Run(); the
  // caller drives Decode() itself. Used by the decoder-queue unit tests.
  explicit DecoderThread(Monitor *monitor, bool start = true);
  ~DecoderThread();
  DecoderThread(DecoderThread &rhs) = delete;
  DecoderThread(DecoderThread &&rhs) = delete;

  void Start();
  void Stop();
  void Join();

  // One iteration of the decode loop: receive a decoded frame from the codec,
  // or send the next packet to it, then publish the decoded image to shared
  // memory. Returns false when there was nothing to do (the caller waits).
  // Run() drives this; it was Monitor::Decode() before the decode loop moved
  // out of the Monitor class.
  bool Decode();

 private:
  void Run();

  Monitor *monitor_;
  std::atomic<bool> terminate_;
  std::thread thread_;
  double avg_send_us_;   // Exponential moving average of send_packet duration (microseconds)
  int send_count_;       // Number of samples (for warmup)
  int64_t last_slow_report_us_ = 0;  // When the decode rate was last reported
  static constexpr int64_t kSlowReportIntervalUs = 60 * 1000 * 1000;
};

#endif
