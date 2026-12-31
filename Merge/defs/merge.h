#pragma once

#include <opencv2/core.hpp>

#include <memory>

// Merging aligned frames into one image, on a grid as fine as the frames' or finer, straight from the camera's
// pixels: Bayer frames are not debayered, each pixel adds to its own colour where it falls, so frames at different
// sub-pixel places fill in each other's missing colours (and, on a finer grid, detail finer than a pixel).
//
// Drizzle: each pixel a square "drop" (Fruchter and Hook), weighted by its overlap with the output pixel.
// Kernel: each pixel a round Gaussian (normalised convolution, Knutsson and Westin) at two widths, the wide one taken
//   where the two agree to within the noise (even light), with samples that stray from the pixel's running mean by
//   more than a few standard deviations (satellites, aircraft, cosmic rays) left out.
// Wronski: B. Wronski et al., "Handheld multi-frame super-resolution", ACM TOG 38 (2019), as described in detail by
//   J. Lafenetre, G. Facciolo and T. Eboli, "Implementing handheld burst super-resolution", IPOL 13 (2023):
//   kernels shaped by the local structure (stretched along edges), and a robustness weight from local colour
//   statistics against the reference frame. This method is the subject of US patent 12,182,967 (Google, expected
//   to expire 2 December 2040) and related patents elsewhere; it is built only with SEPIA_WRONSKI (CMake option).
enum class MergeMethod
{
    Drizzle,
    Kernel,
    Wronski
};

// The frames' noise: variance = alpha * level + beta, in the frames' levels (alpha: levels per electron; beta: the
// read noise's variance).
struct NoiseModel
{
    double alpha = 0;
    double beta = 0;

    bool valid() const
    {
        return alpha > 0 || beta > 0;
    }
};

// The noise of a frame (one channel; Bayer when a_colours is given, its BGR channel for each cell of the 2x2 block
// by row and column), from the differences of neighbouring pixels of each colour, by brightness.
NoiseModel estimateNoise( const cv::Mat& a_frame, const int ( *a_colours )[ 2 ] );

struct MergeSettings
{
    MergeMethod method = MergeMethod::Kernel;
    double scale = 1;    // output pixels per frame pixel, each way
    double drop = 0.7;   // Drizzle: a drop's width, in frame pixels
    double sigma = 0.4;  // Kernel: the narrow Gaussian's standard deviation, in frame pixels
    double sigmaWide = 1.4; // Kernel: the wide one's, taken where the light is even
    double reject = 8;   // Kernel: samples further than this many standard deviations from the mean are left out; 0: none
    double white = 65535; // the frames' top level
    NoiseModel noise;    // estimated from the first frame when not valid
};

// Whether a method was built in (Wronski only with SEPIA_WRONSKI).
bool mergeAvailable( MergeMethod a_method );

class Merge
{
public:
    // a_frameSize: the frames' size. a_channels: 1 (mono, or Bayer with a_colours) or 3 (BGR frames, which only
    // Drizzle takes). a_colours: a Bayer image's BGR channel for each cell of its 2x2 block (row, column), or null.
    Merge( const MergeSettings& a_settings, cv::Size a_frameSize, int a_channels, const int ( *a_colours )[ 2 ] );
    ~Merge();
    Merge( const Merge& ) = delete;
    Merge& operator=( const Merge& ) = delete;

    // a_frame: CV_32FC1 or CV_32FC3 levels. a_warp: from the merged image's frame pixels (the first frame's) to
    // a_frame's. The first frame added is the reference (Wronski).
    void add( const cv::Mat& a_frame, const cv::Matx23d& a_warp );
    // The merged image, 16-bit: BGR for Bayer and BGR frames, else grey; scale times the frames' size. Where no
    // frame fell yet, filled from around.
    cv::Mat mean() const;
    cv::Size size() const;
    int frames() const;
    const NoiseModel& noise() const;
    const MergeSettings& settings() const;

    struct Impl;

private:
    std::unique_ptr< Impl > m_impl;
};
