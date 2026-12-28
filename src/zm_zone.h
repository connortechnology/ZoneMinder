//
// ZoneMinder Zone Class Interfaces, $Date$, $Revision$
// Copyright (C) 2001-2008 Philip Coombes
//
// This program is free software; you can redistribute it and/or
// modify it under the terms of the GNU General Public License
// as published by the Free Software Foundation; either version 2
// of the License, or (at your option) any later version.
//
// This program is distributed in the hope that it will be useful,
// but WITHOUT ANY WARRANTY; without even the implied warranty of
// MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
// GNU General Public License for more details.
//
// You should have received a copy of the GNU General Public License
// along with this program; if not, write to the Free Software
// Foundation, Inc., 51 Franklin Street, Fifth Floor, Boston, MA 02110-1301 USA.
//

#ifndef ZM_ZONE_H
#define ZM_ZONE_H

#include "zm_box.h"
#include "zm_define.h"
#include "zm_config.h"
#include "zm_poly.h"
#include "zm_rgb.h"
#include "zm_utils.h"
#include "zm_zone_stats.h"
#include "zm_vector2.h"

#include <algorithm>
#include <cstdint>
#include <limits>
#include <string>
#include <vector>

#if HAVE_CUDA
#include "zm_cuda_motion.h"
#endif

class Event;
class Image;
class Monitor;

//
// This describes a 'zone', or an area of an image that has certain
// detection characteristics.
//

// What CheckAlarms saw in the last frame, whether or not it scored, for zma's
// --json report. Kept on the Zone rather than in ZoneStats, which is copied
// into every packet and event frame.
struct ZoneDiagnostics {
  Box alarmed_box;        // the alarmed pixels
  Box filtered_box;       // those left after the filter
  int largest_blob = 0;   // before Min/MaxBlobPixels removed any
  Box largest_blob_box;

  void Reset() { *this = ZoneDiagnostics(); }
};

class Zone {
 protected:
  struct Range {
    int lo_x;
    int hi_x;
    int off_x;
  };
  typedef struct {
    uint16_t tag;
    int count;
    int lo_x;
    int hi_x;
    int lo_y;
    int hi_y;
  } BlobStats;
 public:
  typedef enum { ACTIVE=1, INCLUSIVE, EXCLUSIVE, PRECLUSIVE, INACTIVE, PRIVACY } ZoneType;
  typedef enum { ALARMED_PIXELS=1, FILTERED_PIXELS, BLOBS } CheckMethod;

 protected:
  // Inputs
  const std::shared_ptr<Monitor> monitor;

  unsigned int         id;
  std::string label;
  ZoneType    type;
  Polygon     polygon;
  // The frame the polygon, mask and thresholds are in: the monitor's motion
  // frame, or the capture for a privacy zone, which masks the capture itself.
  unsigned int frame_width;
  unsigned int frame_height;
  Rgb         alarm_rgb;
  CheckMethod    check_method;

  int         min_pixel_threshold;
  int         max_pixel_threshold;

  int         min_alarm_pixels;
  int         max_alarm_pixels;

  Vector2       filter_box;
  int         min_filter_pixels;
  int         max_filter_pixels;

  // Blob labels used to live in the mask's own 8-bit pixels, which capped a
  // frame at 254 blobs: past that CheckAlarms abandoned the rest of the zone
  // and reported whatever it had counted so far. They live in a buffer of their
  // own now, so the only limit is how many blobs a frame actually has. Sized
  // for the zone on first use, and only for zones that look for blobs at all.
  std::vector<uint16_t> blob_labels;
  // Index 0 is unused so a label of 0 can mean "not part of a blob".
  std::vector<BlobStats> blob_stats;
  int         min_blob_pixels;
  int         max_blob_pixels;
  int         min_blobs;
  int         max_blobs;

  int         overload_frames;
  int         extend_alarm_frames;
  int         pixel_area;  // pixels the rasterised polygon covers

  // Outputs/Statistics
  bool        alarmed;
  bool        was_alarmed;
  ZoneStats   stats;
  ZoneDiagnostics diag;
  Image      *pg_image;
  Range      *ranges;
  Image      *image;
  std::vector<uint8_t> filter_buffer;

  int         overload_count;
  int         extend_alarm_count;
#if HAVE_CUDA
  // ranges[] as two plain arrays, which is the shape the kernels take.
  std::vector<int> cuda_row_lo_x;
  std::vector<int> cuda_row_hi_x;
#endif
  // Size of the frames this zone is checked against: the monitor's, or the
  // secondary stream's when motion detection runs on that.
  unsigned int width_;
  unsigned int height_;
  std::string diag_path;

 protected:
  void Setup(
    ZoneType p_type,
    const Polygon &p_polygon,
    const Rgb p_alarm_rgb,
    CheckMethod p_check_method,
    int p_min_pixel_threshold,
    int p_max_pixel_threshold,
    int p_min_alarm_pixels,
    int p_max_alarm_pixels,
    const Vector2 &p_filter_box,
    int p_min_filter_pixels,
    int p_max_filter_pixels,
    int p_min_blob_pixels,
    int p_max_blob_pixels,
    int p_min_blobs,
    int p_max_blobs,
    int p_overload_frames,
    int p_extend_alarm_frames);

  void std_alarmedpixels(const Image* pdelta_image, Image* pmask_image, const Image* ppoly_image, unsigned int* pixel_count, unsigned int* pixel_sum, Box* alarmed_box);

  // The alarm rules as pure arithmetic over the stats, shared by the CPU pass
  // and the CUDA one so a zone scores the same either way.
  // The polygon's area, or 1 for a degenerate polygon, as a score divisor.
  int ZoneArea() const;
  bool ScoreAlarmedPixels();
  bool ScoreFilteredPixels();
  bool ScoreBlobs();
  void AdjustScoreForType();

  // CheckAlarms on a delta at this zone's frame size; CheckAlarms then brings
  // what it reports back to the capture size.
  bool CheckAlarmsInFrame(const Image *delta_image);
  void ScaleStatsToCapture();

 public:
  // The frame size a zone is set up for: the monitor's, or the secondary
  // stream's when motion detection runs on that.
  struct Dimensions {
    unsigned int width;
    unsigned int height;
  };

  Zone(
    const std::shared_ptr<Monitor> &p_monitor,
    Dimensions p_size,
    unsigned int p_id,
    const char *p_label,
    ZoneType p_type,
    const Polygon &p_polygon,
    const Rgb p_alarm_rgb,
    CheckMethod p_check_method,
    int p_min_pixel_threshold,
    int p_max_pixel_threshold,
    int p_min_alarm_pixels,
    int p_max_alarm_pixels,
    const Vector2 &p_filter_box,
    int p_min_filter_pixels,
    int p_max_filter_pixels,
    int p_min_blob_pixels,
    int p_max_blob_pixels,
    int p_min_blobs,
    int p_max_blobs,
    int p_overload_frames,
    int p_extend_alarm_frames)
    :
    monitor(p_monitor),
    id(p_id),
    label(p_label),
    blob_stats{},
    stats(p_id),
    width_(p_size.width),
    height_(p_size.height) {
    Setup(p_type, p_polygon, p_alarm_rgb, p_check_method, p_min_pixel_threshold, p_max_pixel_threshold, p_min_alarm_pixels, p_max_alarm_pixels, p_filter_box, p_min_filter_pixels, p_max_filter_pixels, p_min_blob_pixels, p_max_blob_pixels, p_min_blobs, p_max_blobs, p_overload_frames, p_extend_alarm_frames );
  }

  Zone(
    const std::shared_ptr<Monitor> &p_monitor,
    unsigned int p_id,
    const char *p_label,
    ZoneType p_type,
    const Polygon &p_polygon,
    const Rgb p_alarm_rgb,
    CheckMethod p_check_method,
    int p_min_pixel_threshold=15,
    int p_max_pixel_threshold=0,
    int p_min_alarm_pixels=50,
    int p_max_alarm_pixels=75000,
    const Vector2 &p_filter_box = Vector2(3, 3),
    int p_min_filter_pixels=50,
    int p_max_filter_pixels=50000,
    int p_min_blob_pixels=10,
    int p_max_blob_pixels=0,
    int p_min_blobs=0,
    int p_max_blobs=0,
    int p_overload_frames=0,
    int p_extend_alarm_frames=0)
    :
    Zone(p_monitor, FrameDimensions(p_monitor, p_type), p_id, p_label, p_type, p_polygon, p_alarm_rgb,
         p_check_method, p_min_pixel_threshold, p_max_pixel_threshold, p_min_alarm_pixels,
         p_max_alarm_pixels, p_filter_box, p_min_filter_pixels, p_max_filter_pixels,
         p_min_blob_pixels, p_max_blob_pixels, p_min_blobs, p_max_blobs, p_overload_frames,
         p_extend_alarm_frames) {
  }

  // An inactive or privacy zone: only its polygon matters.
  Zone(const std::shared_ptr<Monitor> &p_monitor, Dimensions p_size, unsigned int p_id,
       const char *p_label, ZoneType p_type, const Polygon &p_polygon)
    :
    Zone(p_monitor, p_size, p_id, p_label, p_type, p_polygon, kRGBBlack, (Zone::CheckMethod)0,
         0, 0, 0, 0, Vector2(0, 0), 0, 0, 0, 0, 0, 0, 0, 0) {
  }
  Zone(const std::shared_ptr<Monitor>&p_monitor, unsigned int p_id, const char *p_label, const Polygon &p_polygon)
    :
    Zone(p_monitor, FrameDimensions(p_monitor, Zone::INACTIVE), p_id, p_label, Zone::INACTIVE, p_polygon) {
  }
  Zone(const std::shared_ptr<Monitor>&p_monitor, unsigned int p_id, const char *p_label, ZoneType p_type, const Polygon &p_polygon)
    :
    Zone(p_monitor, FrameDimensions(p_monitor, p_type), p_id, p_label, p_type, p_polygon) {
  }

  Zone(const Zone &z);
  ~Zone();

  inline unsigned int Id() const { return id; }
  inline const char *Label() const { return label.c_str(); }
  const std::string &Name() const { return label; }
  inline ZoneType Type() const { return type; }
  inline bool IsActive() const { return( type == ACTIVE ); }
  inline bool IsInclusive() const { return( type == INCLUSIVE ); }
  inline bool IsExclusive() const { return( type == EXCLUSIVE ); }
  inline bool IsPreclusive() const { return( type == PRECLUSIVE ); }
  inline bool IsInactive() const { return( type == INACTIVE ); }
  inline bool IsPrivacy() const { return( type == PRIVACY ); }
  inline const Image *AlarmImage() const { return image; }
  inline const Polygon &GetPolygon() const { return polygon; }
  inline bool Alarmed() const { return alarmed; }
  inline bool WasAlarmed() const { return was_alarmed; }
  inline void SetAlarm() { was_alarmed = alarmed; alarmed = true; }
  inline void ClearAlarm() { was_alarmed = alarmed; alarmed = false; }
  inline Vector2 GetAlarmCentre() const { return stats.alarm_centre_; }
  inline unsigned int Score() const { return stats.score_; }
  inline CheckMethod GetCheckMethod() const { return check_method; }
  inline int MinAlarmPixels() const { return min_alarm_pixels; }
  inline int MinFilterPixels() const { return min_filter_pixels; }
  inline int MinBlobPixels() const { return min_blob_pixels; }
  inline int MinBlobs() const { return min_blobs; }

  // Drop the scores and boxes of a zone that is not checked this frame.
  inline void ClearStats() { stats.Reset(); }

  inline void ResetStats() {
    alarmed = false;
    was_alarmed = false;
    stats.Reset();
    diag.Reset();
  }
  const ZoneDiagnostics &Diagnostics() const { return diag; }
  void RecordStats( const Event *event );
  ZoneStats const &GetStats() const {
    stats.DumpToLog("GetStats");
    return stats;
  };

  // scale_to_capture brings the stats (and the highlight image) up to the
  // monitor's capture size, for the main stream where the motion frame may be
  // smaller than capture. The secondary-stream feed passes false: it keeps the
  // stats in the feed's own coordinates and scales them itself, and its
  // analysis image stays at the feed size.
  bool CheckAlarms(const Image *delta_image, bool scale_to_capture = true);

#if HAVE_CUDA
  // This zone as the kernels need it. The arrays the spec points at belong to
  // the zone and stay valid until it is reloaded.
  zm::cuda::ZoneSpec CudaSpec();
  // The same rules CheckAlarms applies, run against counts the card produced
  // instead of ones counted here. detector is only touched when the zone
  // alarms and an analysis image is being saved, to fetch the mask for the
  // highlight.
  bool CheckAlarmsCuda(const zm::cuda::ZoneResult &result,
                       zm::cuda::MotionDetector *detector,
                       size_t zone_index);
#endif
  std::string DumpSettings(bool verbose) const;

  static bool ParsePolygonString( const char *polygon_string, Polygon &polygon );
  static bool ParsePercentagePolygon(const char *poly_string, unsigned int width, unsigned int height, Polygon &polygon);
  static bool ClampPolygon(Polygon &polygon, unsigned int width, unsigned int height);
  static bool ParseZoneString( const char *zone_string, unsigned int &zone_id, int &colour, Polygon &polygon );
  static bool ParseCoords(const char *Coords, unsigned int width, unsigned int height, Polygon &polygon, bool &clamped);
  static int RasterArea(const Polygon &polygon, unsigned int width, unsigned int height);
  static int PercentToPixels(double percent, int area);
  static int ScaleLimit(double value, double factor);
  static size_t Count(const std::shared_ptr<Monitor> &monitor);
  static std::vector<Zone> Load(const std::shared_ptr<Monitor> &monitor);
  // Moving a zone stored in capture pixels onto a smaller motion frame.
  // Corners keep their place in the frame; pixel counts scale by area and
  // lengths by width, and neither drops to 0 unless it was 0.
  static Polygon ScalePolygon(const Polygon &polygon, unsigned int from_width, unsigned int from_height,
                              unsigned int to_width, unsigned int to_height);
  static int ScalePixelCount(int count, double area_ratio);
  // A filter box side scaled by ratio. A box of 1x1 does no filtering, so a
  // side of 2 or more never scales below 2: shrinking the frame must not turn
  // the zone's noise filtering off.
  static int ScaleFilterLength(int length, double ratio);
  // The columns Load selects, in the order LoadRow reads them. zma uses these
  // to rebuild a zone from its saved row with some values replaced.
  static const StringVector kLoadColumns;
  static std::string LoadColumnsSql() { return Join(kLoadColumns); }
  static bool LoadRow(const std::shared_ptr<Monitor> &monitor, const char *const *dbrow,
                      std::vector<Zone> &zones);

  // A Zones row as stored: coordinates and thresholds before they are turned
  // into pixels for a particular frame size.
  struct Spec {
    unsigned int id = 0;
    std::string name;
    ZoneType type = ACTIVE;
    std::string coords;
    int alarm_rgb = 0;           // as stored, BGR
    CheckMethod check_method = ALARMED_PIXELS;
    int min_pixel_threshold = 0;
    int max_pixel_threshold = 0;
    // Percent of the zone's area when coords are percentages, else pixels
    double min_alarm_pixels = 0;
    double max_alarm_pixels = 0;
    int filter_x = 0;
    int filter_y = 0;
    double min_filter_pixels = 0;
    double max_filter_pixels = 0;
    double min_blob_pixels = 0;
    double max_blob_pixels = 0;
    int min_blobs = 0;
    int max_blobs = 0;
    int overload_frames = 0;
    int extend_alarm_frames = 0;
  };
  // One row in kLoadColumns order.
  static Spec SpecFromRow(const char *const *dbrow);
  static std::vector<Spec> LoadSpecs(const std::shared_ptr<Monitor> &monitor);
  // Appends the zone for spec, set up for frames of the given size; false when
  // the polygon cannot be parsed. Coordinates and pixel thresholds are drawn
  // for the monitor's size and scaled when size differs, so the zone covers
  // the same part of the picture on a smaller stream.
  static bool Build(const std::shared_ptr<Monitor> &monitor, const Spec &spec, Dimensions size,
                    std::vector<Zone> &zones);
  static std::vector<Zone> Build(const std::shared_ptr<Monitor> &monitor,
                                 const std::vector<Spec> &zone_specs, Dimensions size);
  static Dimensions MonitorDimensions(const std::shared_ptr<Monitor> &monitor);
  // The frame a zone of this type is checked against on the main stream: a
  // privacy zone masks the capture frame, so it stays at capture size; every
  // other zone is checked on the (possibly downscaled) motion frame.
  static Dimensions FrameDimensions(const std::shared_ptr<Monitor> &monitor, ZoneType type);
  inline Dimensions Size() const { return {width_, height_}; }
  // Stats measured on frames of size `from`, restated for frames of size `to`:
  // pixel counts by the area ratio, positions by each side. Scores, blob
  // counts and the pixel difference do not depend on size.
  static ZoneStats ScaleStats(const ZoneStats &stats, Dimensions from, Dimensions to);
  //=================================================
  bool CheckOverloadCount();
  int GetOverloadCount();
  void SetOverloadCount(int nOverCount);
  int GetOverloadFrames();
  //=================================================
  bool CheckExtendAlarmCount();
  int GetExtendAlarmCount();
  void SetExtendAlarmCount(int nOverCount);
  int GetExtendAlarmFrames();
  void SetScore(unsigned int nScore);
  void SetAlarmImage(const Image* srcImage);
  void BuildAlarmHighlight(Image *mask, bool edges_only);

  inline const Image *getPgImage() const { return pg_image; }
  inline const Range *getRanges() const { return ranges; }
};

#endif // ZM_ZONE_H
