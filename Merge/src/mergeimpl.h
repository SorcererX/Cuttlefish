#pragma once

#include "merge.h"

#include <memory>

// What the methods share: the output grid, the frames' colours, and making the mean from sums and weights.
struct Merge::Impl
{
    MergeSettings settings;
    cv::Size frameSize;
    cv::Size outSize;
    int inChannels = 1;
    bool bayer = false;
    int colours[ 2 ][ 2 ] = {};
    int outChannels = 1; // 3 for Bayer and BGR frames
    int frames = 0;

    virtual ~Impl() = default;
    virtual void add( const cv::Mat& a_frame, const cv::Matx23d& a_warp ) = 0;
    virtual cv::Mat mean() const = 0;

    // The colour (output channel) of frame pixel (a_x, a_y).
    int colourAt( int a_x, int a_y ) const
    {
        return bayer ? colours[ a_y & 1 ][ a_x & 1 ] : 0;
    }

    // Output pixel (a_x, a_y)'s centre on the first frame: ((x + 0.5) / scale - 0.5, ...).
    double stackX( int a_x ) const
    {
        return ( a_x + 0.5 ) / settings.scale - 0.5;
    }

    double stackY( int a_y ) const
    {
        return ( a_y + 0.5 ) / settings.scale - 0.5;
    }
};

// The mean of sums and weights (a_weight: one channel, or one per channel of a_sum), to 16 bits. Where the weight is
// a_thin or less, a coarse grid's mean (the sums and weights averaged over blocks of a_block) fills in, with the
// weight of a_thin: holes are filled from around and thin places are steadied.
cv::Mat normalise( const cv::Mat& a_sum, const cv::Mat& a_weight, int a_block, float a_thin );

std::unique_ptr< Merge::Impl > makeWronski();
