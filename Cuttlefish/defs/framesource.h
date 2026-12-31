#ifndef FRAMESOURCE_H
#define FRAMESOURCE_H
#include <array>
#include <chrono>
#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <mutex>
#include "stacker.h"
#include <opencv2/core.hpp>
#include <string>
#include <thread>
#include <vector>

namespace sepia
{
    class Reader;
}

// The stretch's curve between its black (0) and white (1) levels: the midtones transfer function, which takes
// a_midtone to 0.5 and keeps 0 and 1. A midtone of 0.5 is a straight line; below it, the darker levels are brightened.
inline float midtoneTransfer( float a_midtone, float a_level )
{
    if( a_level <= 0.0f || a_level >= 1.0f )
    {
        return a_level <= 0.0f ? 0.0f : 1.0f;
    }

    return ( a_midtone - 1.0f ) * a_level / ( ( 2.0f * a_midtone - 1.0f ) * a_level - a_midtone );
}

// The levels of an image as it came from the stream (before any stretch), from about a million of its samples.
struct Levels
{
    static constexpr int sm_bins = 256;
    bool m_valid = false;
    // One histogram for grey images, else one each for red, green and blue; sm_bins bins from 0 to m_top.
    std::vector< std::array< float, sm_bins > > m_bins;
    std::vector< double > m_mean;
    uint32_t m_top = 0;
    // Samples at or above this count as clipped: the highest value the image's bits hold (e.g. 65532 for 14 bits
    // in the high bits of 16), or the level the user gave (FrameSource::m_saturationLevel).
    uint32_t m_clip = 0;
    double m_clippedPercent = 0;
};

struct ChannelStats
{
    double m_mean = 0;
    double m_median = 0;
    double m_stdDev = 0;
    uint32_t m_min = 0;
    uint32_t m_max = 0;
};

// The three spikes a Bahtinov mask makes of a star, found in a region (FrameSource::m_bahtinov). In focus, the
// middle spike crosses where the outer two do.
struct BahtinovStats
{
    bool m_found = false;
    // Each spike as a line: a point on it and its direction (unit length), in the image's pixels.
    std::array< cv::Point2d, 3 > m_points;
    std::array< cv::Point2d, 3 > m_directions;
    // Which of them is the middle spike, and where the outer two cross.
    int m_middle = 0;
    cv::Point2d m_crossing;
    // The middle spike's distance from that crossing, in the image's pixels: 0 in focus, its sign telling the side.
    double m_offset = 0;
};

// The selected region of an image (FrameSource::setSelection), as it came from the stream; from all its pixels.
struct RegionStats
{
    bool m_valid = false;
    cv::Rect m_rect;
    // One for grey images, else red, green and blue.
    std::vector< ChannelStats > m_channels;
    // The brightest sample, and whether it is clipped (see Levels::m_clip).
    uint32_t m_peak = 0;
    bool m_saturated = false;
    // The saturation level used (see Levels::m_clip).
    uint32_t m_clip = 0;
    // Focus. With a star in the region (the brightest group of at least 4 connected pixels well above the
    // background): its half-flux radius (the flux-weighted mean distance from its centre, as focusing tools use
    // it) in pixels, and its centre in the image's pixels.
    bool m_star = false;
    double m_hfr = 0;
    cv::Point2d m_centre;
    // For any subject: the gradient energy relative to the brightness, higher when sharper.
    double m_contrast = 0;
    BahtinovStats m_bahtinov;
};

struct FieldStar
{
    cv::Point2f m_centre;
    float m_hfr = 0;
};

// The stars' sharpness across a whole image (FrameSource::m_field): the median half-flux radius in each tile of a
// 3x3 grid, for tilt (corners unlike each other) and field curvature (corners unlike the centre).
struct FieldStats
{
    static constexpr int sm_tiles = 3;
    bool m_valid = false;
    // The size of the image measured.
    cv::Size m_size;
    // Per tile, in row order: the median HFR in pixels (0 with fewer than 3 stars) and the stars used.
    std::array< double, sm_tiles * sm_tiles > m_hfr{};
    std::array< int, sm_tiles * sm_tiles > m_stars{};
    int m_total = 0;
    // With all four corners measured: their spread relative to their mean (tilt), and their mean relative to the
    // centre's (curvature), in percent.
    bool m_corners = false;
    double m_tilt = 0;
    double m_curvature = 0;
    // The brightest stars used, to show them.
    std::vector< FieldStar > m_shown;
    double m_ms = 0;
};

// Buffers for measuring a region, kept from frame to frame.
struct RegionWork
{
    // Per band of rows (measured in parallel): samples per level and histogram, the grey image's levels, the
    // bits used.
    std::vector< std::vector< uint32_t > > m_counts;
    std::vector< std::vector< uint32_t > > m_greyCounts;
    std::vector< uint32_t > m_bits;
    // The region in grey (one pixel per 2x2 Bayer block, channels added), for the focus values.
    cv::Mat m_grey;
    cv::Mat m_gradientX;
    cv::Mat m_gradientY;
    cv::Mat m_mask;
    cv::Mat m_labels;
    cv::Mat m_componentStats;
    cv::Mat m_centroids;
    // For the Bahtinov spikes: the pixels used (x, y, weight) and the line accumulator.
    std::vector< cv::Point3f > m_points;
    std::vector< float > m_hough;
};

// One image of a frame, converted to 8-bit grey (CV_8UC1) or BGR (CV_8UC3) for display.
struct ViewImage
{
    cv::Mat m_pixels;
    // The image measured and shown (CV_8UC1, CV_16UC1, CV_8UC3 or CV_8UC4): as it came from the stream, less the
    // dark frame while one is subtracted, or the live stack (CV_16UC1 or CV_16UC3) while it is shown.
    cv::Mat m_raw;
    // As it came from the stream, while a dark frame is subtracted (else empty: m_raw is).
    cv::Mat m_original;
    // The saturation level instead of the automatic one, or 0: the user's, or the original's while a dark frame
    // is subtracted (the subtracted values no longer show which bits are used).
    uint32_t m_saturation = 0;
    // The camera's white level from the stream (its bits and how far they are shifted up), or 0 when unknown: the
    // saturation level then, unless the user gives one.
    uint32_t m_whiteLevel = 0;
    bool m_darkSubtracted = false;
    // The frames in the stack shown instead of the frame, or 0.
    int m_stacked = 0;
    // A stack's drizzle scale: the image is that many times the camera's pixels (1: not drizzled).
    double m_drizzle = 1;
    // Filled while FrameSource::m_analyse or m_highlightClipped is on.
    Levels m_levels;
    // Filled for the selected image while there is a selection.
    RegionStats m_region;
    // The last field measurement of this image while FrameSource::m_field is on (it takes about a second).
    FieldStats m_field;
    // From the stream's image header.
    uint32_t m_fourcc = 0;
    uint32_t m_bpp = 0;
    uint32_t m_frameNumber = 0;
    uint32_t m_tvSec = 0;
    uint32_t m_tvUsec = 0;
    // Where the image is on the sensor (its top left pixel, in pixels at its binning) and its binning (0: unknown).
    uint32_t m_offsetX = 0;
    uint32_t m_offsetY = 0;
    uint32_t m_binning = 0;
    // The input levels shown as black and white when stretched (in the input's units, e.g. 0..65535), else 0.
    uint32_t m_black = 0;
    uint32_t m_white = 0;
};

struct ViewFrame
{
    std::vector< ViewImage > m_images;
    // The stream's sequence of the frame (it starts again when the stream is created anew).
    uint64_t m_sequence = 0;
    // Counts the frames this viewer converted, so take() can tell a newer one.
    uint64_t m_serial = 0;
    double m_convertMs = 0;
};

// How single-channel colour (Bayer) images are shown; mono images are always grey.
enum class Colour
{
    Bilinear,
    EdgeAware,
    MalvarHeCutler,
    Vng,
    Gbtf,
    Ri,
    Mlri,
    Grey,
    Raw
};

// Reads a SepiaStream in its own thread and converts each new frame for display. The size and format may change
// from frame to frame. Waits for the stream to appear, and opens it again when its writer creates it anew
// (SensorInterface removes its streams when it exits).
class FrameSource
{
public:
    enum class State
    {
        WaitingForStream,
        WaitingForFrames,
        Streaming
    };

    explicit FrameSource( const std::string& a_name );
    ~FrameSource();
    FrameSource( const FrameSource& ) = delete;
    FrameSource& operator=( const FrameSource& ) = delete;

    // Reads another stream from now on.
    void setName( const std::string& a_name );
    // Measures this region of image a_image (in its pixels) in each frame; a_image -1 for none.
    void setSelection( int a_image, const cv::Rect& a_rect );
    std::string name() const;

    // Swaps the newest converted frame into a_frame if it is newer than the one a_frame holds.
    bool take( ViewFrame& a_frame );

    State state() const;
    double inputFps() const;
    // Frames the writer published that were not converted (this viewer was slower than the camera).
    uint64_t skippedFrames() const;
    // Why the last frame could not be shown, or empty.
    std::string problem() const;

    std::atomic< Colour > m_colour{ Colour::EdgeAware };
    // Shows the levels from the darkest 0.1 % to the brightest 0.1 % of each image as black to white.
    std::atomic_bool m_stretch{ false };
    // While on, the stretch shows these levels (in the input's units, e.g. 0..65535) as black and white instead.
    std::atomic_bool m_manualStretch{ false };
    std::atomic< uint32_t > m_manualBlack{ 0 };
    std::atomic< uint32_t > m_manualWhite{ 255 };
    // The stretch's midtone (see midtoneTransfer()), between its black and white levels: 0.5 is linear.
    std::atomic< float > m_midtone{ 0.5f };
    // Fills each image's m_levels.
    std::atomic_bool m_analyse{ false };
    // Shows clipped pixels (at Levels::m_clip) in red.
    std::atomic_bool m_highlightClipped{ false };
    // The saturation level (in the input's units) instead of the automatic one, or 0 for automatic.
    std::atomic< uint32_t > m_saturationLevel{ 0 };
    // Colours grey levels by a palette instead (0 none, see FrameSource::sm_palettes).
    std::atomic< int > m_palette{ 0 };
    static constexpr const char* sm_palettes[] = { "None", "Turbo", "Viridis", "Inferno", "Hot", "Jet" };
    // Subtracts the dark frame taken (takeDark()) from each image of its size and format.
    std::atomic_bool m_subtractDark{ false };
    // Stacks image m_stackImage live (stacker()), showing the stack instead of it while m_showStack.
    std::atomic_bool m_stacking{ false };
    std::atomic_bool m_showStack{ true };
    std::atomic< int > m_stackImage{ 0 };

    // Averages the next a_frames frames of each image into its dark frame (take it with the telescope covered, at
    // the exposure, gain and temperature of the frames it is for).
    void takeDark( int a_frames )
    {
        m_darkRequest = a_frames;
    }

    void clearDark();

    struct DarkStatus
    {
        // While a dark frame is being taken: the frames averaged so far, of m_wanted.
        int m_wanted = 0;
        int m_progress = 0;
        // The dark frame of image 0: the frames in it (0 for none), its size, its place on the sensor and binning.
        int m_frames = 0;
        cv::Size m_size;
        cv::Point m_offset;
        uint32_t m_binning = 0;
        // Subtracting was on but an image was not within the dark frame's region, or not of its binning or format.
        bool m_mismatch = false;
    };

    DarkStatus darkStatus() const;
    // A copy of image a_image's dark frame, and where it is on the sensor and its binning; false if it has none.
    bool darkFrame( int a_image, cv::Mat& a_dark, uint32_t& a_fourcc, cv::Point* a_offset = nullptr, uint32_t* a_binning = nullptr ) const;

    Stacker& stacker()
    {
        return m_stacker;
    }

    // Looks for a Bahtinov mask's spikes in the selection (RegionStats::m_bahtinov).
    std::atomic_bool m_bahtinov{ false };
    // Measures the stars across image m_fieldImage about once a second, in a thread of its own (ViewImage::m_field).
    std::atomic_bool m_field{ false };
    std::atomic< int > m_fieldImage{ 0 };

private:
    void run();
    bool convert( sepia::Reader& a_reader, ViewFrame& a_frame );
    // The stream's image into a_image.m_raw (less the dark frame), then from m_raw its levels and pixels.
    bool prepareImage( const void* a_data, uint32_t a_width, uint32_t a_height, uint32_t a_bpp, uint32_t a_fourcc, int a_index,
                       ViewImage& a_image );
    void renderImage( ViewImage& a_image );
    void finishDark( const ViewFrame& a_frame );
    // Both, as before (tests).
    bool convertImage( const void* a_data, uint32_t a_width, uint32_t a_height, uint32_t a_bpp, uint32_t a_fourcc,
                       ViewImage& a_image );
    void setProblem( const std::string& a_problem );
    void highlightClipped( const cv::Mat& a_raw, ViewImage& a_image );
    void runField();
    void updateField( int a_index, ViewImage& a_image );

    mutable std::mutex m_mutex;
    std::string m_name;
    bool m_nameChanged = false;
    int m_selectionImage = -1;
    cv::Rect m_selectionRect;
    ViewFrame m_ready;
    std::string m_problem;

    std::atomic< State > m_state{ State::WaitingForStream };
    std::atomic< double > m_inputFps{ 0 };
    std::atomic< uint64_t > m_skipped{ 0 };
    std::atomic_bool m_stop{ false };
    cv::Mat m_scaled;    // 16-bit images in 8 bits
    cv::Mat m_stretched; // stretched 8-bit images
    // The 16-bit stretch with a curve, as a table, and the black, white and midtone it was made for.
    std::vector< uint8_t > m_curve;
    uint32_t m_curveBlack = 0;
    uint32_t m_curveWhite = 0;
    float m_curveMidtone = -1.0f;
    std::vector< uint32_t > m_counts; // samples per level, for Levels
    cv::Mat m_planes[ 4 ];
    cv::Mat m_extreme;
    cv::Mat m_high;
    cv::Mat m_colourPixels;
    RegionWork m_regionWork;
    // Dark frames, per image: the conversion thread takes and uses them, the window may copy or clear them.
    // A dark frame, with the region of the sensor it was taken of: it is subtracted from images within it.
    struct Dark
    {
        cv::Mat m_mean;
        uint32_t m_fourcc = 0;
        uint32_t m_clip = 0;
        // The frames' white level (0 unknown): frames of another (the camera's shift changed) do not match.
        uint32_t m_whiteLevel = 0;
        int m_frames = 0;
        cv::Point m_offset;
        uint32_t m_binning = 0;
    };

    // The part of a_dark under a_image (of a_raw's size and type), or an empty rectangle when a_dark does not cover
    // it with the same binning and format.
    static cv::Rect darkPart( const Dark& a_dark, const ViewImage& a_image, const cv::Mat& a_raw );

    mutable std::mutex m_darkMutex;
    std::vector< Dark > m_darks;
    std::atomic< int > m_darkRequest{ 0 };
    int m_darkTarget = 0;
    int m_darkTaken = 0;
    std::vector< cv::Mat > m_darkSums;
    std::vector< uint32_t > m_darkBits;
    std::vector< uint32_t > m_darkFourccs;
    // The region of each dark frame being taken: frames of another region are left out.
    std::vector< cv::Point > m_darkOffsets;
    std::vector< uint32_t > m_darkBinnings;
    std::vector< uint32_t > m_darkWhiteLevels;
    // The frames added to each sum (frames of another size or region are not).
    std::vector< int > m_darkAdded;
    std::atomic< int > m_darkProgress{ 0 };
    std::atomic< int > m_darkWanted{ 0 };
    std::atomic_bool m_darkMismatch{ false };
    bool m_mismatchNow = false;
    // The live stack, and the copy of it shown.
    Stacker m_stacker;
    cv::Mat m_stackShown;
    uint32_t m_stackShownFourcc = 0;
    uint64_t m_stackSerial = 0;
    int m_stackShownFrames = 0;
    double m_stackShownScale = 1;
    bool m_stackDarkSubtracted = false;
    // The white level of the frames in the stack: a camera's shift to 16 bits changed starts it again.
    uint32_t m_stackWhiteLevel = 0;
    // The field measurement's thread: the image it is given, and its last result.
    std::mutex m_fieldMutex;
    std::condition_variable m_fieldWake;
    bool m_fieldPending = false;
    bool m_fieldBusy = false;
    cv::Mat m_fieldRaw;
    uint32_t m_fieldFourcc = 0;
    uint32_t m_fieldSaturation = 0;
    int m_fieldRawImage = -1;
    std::chrono::steady_clock::time_point m_fieldLast;
    FieldStats m_fieldResult;
    int m_fieldResultImage = -1;
    RegionWork m_fieldWork;
    std::thread m_thread;
    std::thread m_fieldThread;
};

#endif // FRAMESOURCE_H
