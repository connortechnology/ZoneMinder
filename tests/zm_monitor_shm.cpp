/*
 * This file is part of the ZoneMinder Project. See AUTHORS file for Copyright information
 *
 * This program is free software; you can redistribute it and/or modify it
 * under the terms of the GNU General Public License as published by the
 * Free Software Foundation; either version 2 of the License, or (at your
 * option) any later version.
 *
 * This program is distributed in the hope that it will be useful, but WITHOUT
 * ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or
 * FITNESS FOR A PARTICULAR PURPOSE. See the GNU General Public License for
 * more details.
 *
 * You should have received a copy of the GNU General Public License along
 * with this program. If not, see <http://www.gnu.org/licenses/>.
 */

#include "zm_catch2.h"

#include "zm_config.h"
#include "zm_monitor.h"
#include "zm_packet.h"

#include <chrono>
#include <cstdlib>
#include <string>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

// Monitor::connect() returns false with shared_data still null on every one of
// its failure paths: the mmap file cannot be opened (wrong ownership after a
// package upgrade), fstat fails, ftruncate cannot grow it (/dev/shm out of
// space, which a container with the default 64MB tmpfs hits quickly -- one
// 720x480 monitor with 10 buffers already asks for ~20MB), or mmap itself
// fails.
//
// zmc's startup loop reacts to that by retrying:
//
//     while (!monitor->connect() and !zm_terminate) {
//       Warning("Couldn't connect to monitor %d", monitor->Id());
//       monitor->SetHeartbeatTime(std::chrono::system_clock::now());
//       sleep(1);
//     }
//
// so the very first thing it does after a failed connect is write through the
// null pointer, and zmc dies with SIGSEGV at address 0x80 instead of retrying.
// The surrounding accessors in zm_monitor.h already guard with
// `if (shared_data && shared_data->valid)`; these did not.
namespace {

void EnsureConfig() {
  if (!config.font_file_location) config.font_file_location = "";
  if (!config.event_close_mode) config.event_close_mode = "idle";
}

// A Monitor that has never connected, so shared_data is null -- exactly the
// state zmc is in while its retry loop spins.
class UnconnectedMonitor : public Monitor {
 public:
  UnconnectedMonitor() : Monitor() {}
};

}  // namespace

TEST_CASE("Monitor shm time accessors are safe before connect()", "[Monitor]") {
  EnsureConfig();
  UnconnectedMonitor monitor;

  REQUIRE_FALSE(monitor.isConnected());

  SECTION("SetHeartbeatTime does not fault (zmc's connect retry loop)") {
    REQUIRE_NOTHROW(monitor.SetHeartbeatTime(std::chrono::system_clock::now()));
  }

  SECTION("SetStartupTime does not fault") {
    REQUIRE_NOTHROW(monitor.SetStartupTime(std::chrono::system_clock::now()));
  }

  SECTION("GetStartupTime does not fault") {
    REQUIRE_NOTHROW(monitor.GetStartupTime());
  }
}

// zmc used to call umask(0) before creating its map file and never put it
// back, so every file it made afterwards (logs, event videos) was world
// writable.
TEST_CASE("Creating the monitor map file leaves the umask as it was", "[Monitor]") {
  char dir[] = "/tmp/zm_mapfile_XXXXXX";
  REQUIRE(mkdtemp(dir) != nullptr);
  std::string path = std::string(dir) + "/zm.mmap.1";

  mode_t old_umask = umask(022);
  int fd = OpenMonitorMapFile(path.c_str(), true);
  mode_t after = umask(old_umask);
  REQUIRE(fd >= 0);
  close(fd);

  REQUIRE(after == 022);

  struct stat st;
  REQUIRE(stat(path.c_str(), &st) == 0);
  REQUIRE((st.st_mode & 0777) == 0660);

  unlink(path.c_str());
  rmdir(dir);
}

TEST_CASE("Monitor image buffer count of zero or less is raised to 2", "[Monitor]") {
  REQUIRE(Monitor::SanitiseImageBufferCount(0) == 2);
  REQUIRE(Monitor::SanitiseImageBufferCount(-5) == 2);
  REQUIRE(Monitor::SanitiseImageBufferCount(1) == 1);
  REQUIRE(Monitor::SanitiseImageBufferCount(2) == 2);
  REQUIRE(Monitor::SanitiseImageBufferCount(3) == 3);
  REQUIRE(Monitor::SanitiseImageBufferCount(300) == 300);
}
#if ZM_MEM_MAPPED
namespace {

// A Monitor whose shared memory is an anonymous mapping, so disconnect() can unmap it.
class MappedMonitor : public Monitor {
 public:
  MappedMonitor() : Monitor() {}
  bool MapAnonymous() {
    mem_size = 4096;
    void *p = mmap(nullptr, mem_size, PROT_READ | PROT_WRITE, MAP_SHARED | MAP_ANONYMOUS, -1, 0);
    if (p == MAP_FAILED) return false;
    mem_ptr = static_cast<unsigned char *>(p);
    shared_data = reinterpret_cast<SharedData *>(mem_ptr);
    trigger_data = reinterpret_cast<TriggerData *>(mem_ptr + 1024);
    trigger_data->trigger_state = TRIGGER_ON;
    return true;
  }
  bool HasTriggerData() const { return trigger_data != nullptr; }
  bool TriggerIsOn() const { return GetTriggerState() == TRIGGER_ON; }
  bool TriggerIsCancel() const { return GetTriggerState() == TRIGGER_CANCEL; }
};

}  // namespace

// disconnect() unmapped the segment but left trigger_data (and the other pointers into it)
// set, so GetTriggerState() read unmapped memory afterwards.
TEST_CASE("Monitor::disconnect clears the pointers into the unmapped shared memory", "[Monitor]") {
  EnsureConfig();
  MappedMonitor monitor;
  REQUIRE(monitor.MapAnonymous());
  REQUIRE(monitor.TriggerIsOn());
  REQUIRE(monitor.disconnect());
  REQUIRE_FALSE(monitor.HasTriggerData());
  REQUIRE(monitor.TriggerIsCancel());
}
#endif

namespace {

// A monitor with its image rings in ordinary memory, as connect() leaves them.
class RingMonitor : public Monitor {
 public:
  static constexpr int kSlots = 3;
  RingMonitor() : Monitor() {
    width = camera_width = 64;
    height = camera_height = 48;
    image_buffer_count = kSlots;
    shm_slot_size = 64 * 48 * 4;
    shared_data = &data_;
    data_.last_decoder_index = data_.last_analysis_index = data_.last_read_index = kSlots;
    shared_timestamps = times_;
    shared_analysis_timestamps = analysis_times_;
    image_pixelformats = formats_;
    analysis_image_pixelformats = analysis_formats_;
    for (int i = 0; i < kSlots; i++) {
      formats_[i] = analysis_formats_[i] = AV_PIX_FMT_NONE;
      image_buffer.push_back(Slot(pixels_[i]));
      analysis_image_buffer.push_back(Slot(analysis_pixels_[i]));
    }
  }
  ~RingMonitor() {
    for (Image *i : image_buffer) delete i;
    for (Image *i : analysis_image_buffer) delete i;
    image_buffer.clear();
    analysis_image_buffer.clear();
    shared_data = nullptr;
    shared_timestamps = shared_analysis_timestamps = nullptr;
    image_pixelformats = analysis_image_pixelformats = nullptr;
  }
  // What the decoder thread does with a picture
  void Decoded(int index, uint8_t luma, time_t at) {
    Image image(64, 48, ZM_COLOUR_GRAY8, ZM_SUBPIX_ORDER_NONE);
    memset(image.Buffer(), luma, image.Size());
    WriteShmFrame(index, &image);
    times_[index] = {at, 0};
    data_.last_decoder_index = index;
  }
  void Analysed(int count, int luma) {
    ZMPacket packet;
    packet.image_index = count;
    packet.timestamp = SystemTimePoint(Seconds(1000 + count));
    if (luma >= 0) {
      packet.in_frame = av_frame_ptr{av_frame_alloc()};
      packet.in_frame->format = AV_PIX_FMT_GRAY8;
      packet.in_frame->width = 64;
      packet.in_frame->height = 48;
      REQUIRE(av_frame_get_buffer(packet.in_frame.get(), 0) == 0);
      memset(packet.in_frame->data[0], luma, packet.in_frame->linesize[0] * 48);
    }
    PublishAnalysis(packet, count);
  }
  const SharedData &Data() const { return data_; }

 private:
  static Image *Slot(uint8_t *pixels) {
    Image *image = new Image(64, 48, ZM_COLOUR_YUV420P, ZM_SUBPIX_ORDER_YUV420P, pixels, 64 * 48 * 4, 0);
    image->HoldBuffer(true);
    return image;
  }
  SharedData data_ = {};
  timeval times_[kSlots] = {}, analysis_times_[kSlots] = {};
  AVPixelFormat formats_[kSlots], analysis_formats_[kSlots];
  alignas(64) uint8_t pixels_[kSlots][64 * 48 * 4] = {};
  alignas(64) uint8_t analysis_pixels_[kSlots][64 * 48 * 4] = {};
};

}  // namespace

// With only keyframes decoded, most packets have no picture. Analysis still
// moved on to the next slot for each of them, so a console thumbnail was black
// or showed whatever was left there. A keyframe interval that is a multiple of
// the number of slots only ever filled one of them.
TEST_CASE("A still shows the last decoded picture between keyframes", "[Monitor][keyframes]") {
  EnsureConfig();
  RingMonitor monitor;
  SystemTimePoint at;

  // Analysing has started but no keyframe has come
  monitor.Analysed(1, -1);
  CHECK(monitor.LatestImage(at) == nullptr);

  for (int count = 2; count < 50; count++) {
    CAPTURE(count);
    const int keyframe = (count - 2) / 15 * 15 + 2;
    monitor.Analysed(count, count == keyframe ? 50 + count : -1);
    REQUIRE(monitor.Data().analysis_image_count == count);
    const Image *image = monitor.LatestImage(at);
    REQUIRE(image != nullptr);
    REQUIRE(image->PixFormat() == AV_PIX_FMT_GRAY8);
    REQUIRE(int(*image->Buffer(10, 10)) == 50 + keyframe);
    REQUIRE(at == SystemTimePoint(Seconds(1000 + keyframe)));
  }
}

TEST_CASE("A still comes from the decoder until something is analysed", "[Monitor][keyframes]") {
  EnsureConfig();
  RingMonitor monitor;
  SystemTimePoint at;
  CHECK(monitor.LatestImage(at) == nullptr);
  monitor.Decoded(2, 90, 500);
  monitor.Analysed(1, -1);
  const Image *image = monitor.LatestImage(at);
  REQUIRE(image != nullptr);
  CHECK(int(*image->Buffer(10, 10)) == 90);
  CHECK(at == SystemTimePoint(Seconds(500)));
}
