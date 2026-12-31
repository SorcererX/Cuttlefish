#include "mergeimpl.h"

#include <opencv2/core/utility.hpp>
#include <opencv2/imgproc.hpp>

#include <algorithm>
#include <cmath>
#include <stdexcept>
#include <vector>

namespace
{
    // Drizzle: each frame pixel a square drop, its value given to the output pixels it overlaps, by the overlap.
    struct Drizzle : Merge::Impl
    {
        cv::Mat sum;
        cv::Mat weight; // per colour for Bayer frames, else one for all channels

        void init()
        {
            sum = cv::Mat::zeros( outSize, CV_MAKETYPE( CV_32F, outChannels ) );
            weight = cv::Mat::zeros( outSize, CV_MAKETYPE( CV_32F, bayer ? 3 : 1 ) );
        }

        void add( const cv::Mat& a_frame, const cv::Matx23d& a_warp ) override
        {
            if( sum.empty() )
            {
                init();
            }

            const int channels = a_frame.channels();
            const double scale = settings.scale;
            // Half an output pixel and half a drop, in the frame's pixels (the warp keeps sizes).
            const double half = 0.5 / scale;
            const double drop = 0.5 * settings.drop;
            const double reach = half + drop;
            const int columns = a_frame.cols;
            const int rows = a_frame.rows;
            // Each output pixel gathers the drops that overlap it, weighted by the overlap: rows in parallel. Its
            // square is taken as upright in the frame (exact for shifts, close for the small turns between frames).
            cv::parallel_for_( cv::Range( 0, sum.rows ), [ & ]( const cv::Range& a_rows )
            {
                for( int y = a_rows.start; y < a_rows.end; y++ )
                {
                    float* s = sum.ptr< float >( y );
                    float* wt = weight.ptr< float >( y );
                    const double sy = stackY( y );
                    const double baseU = a_warp( 0, 1 ) * sy + a_warp( 0, 2 );
                    const double baseV = a_warp( 1, 1 ) * sy + a_warp( 1, 2 );
                    for( int x = 0; x < sum.cols; x++ )
                    {
                        const double sx = stackX( x );
                        const double u = a_warp( 0, 0 ) * sx + baseU;
                        const double v = a_warp( 1, 0 ) * sx + baseV;
                        const int i0 = std::max( 0, static_cast< int >( std::ceil( u - reach ) ) );
                        const int i1 = std::min( columns - 1, static_cast< int >( std::floor( u + reach ) ) );
                        const int j0 = std::max( 0, static_cast< int >( std::ceil( v - reach ) ) );
                        const int j1 = std::min( rows - 1, static_cast< int >( std::floor( v + reach ) ) );
                        for( int j = j0; j <= j1; j++ )
                        {
                            const double wy = std::min( v + half, j + drop ) - std::max( v - half, j - drop );
                            if( wy <= 0 )
                            {
                                continue;
                            }

                            const float* line = a_frame.ptr< float >( j );
                            for( int i = i0; i <= i1; i++ )
                            {
                                const double wx = std::min( u + half, i + drop ) - std::max( u - half, i - drop );
                                if( wx <= 0 )
                                {
                                    continue;
                                }

                                const float w = static_cast< float >( wx * wy );
                                if( bayer )
                                {
                                    const int colour = colourAt( i, j );
                                    s[ 3 * x + colour ] += w * line[ i ];
                                    wt[ 3 * x + colour ] += w;
                                }
                                else
                                {
                                    for( int c = 0; c < channels; c++ )
                                    {
                                        s[ channels * x + c ] += w * line[ channels * i + c ];
                                    }

                                    wt[ x ] += w;
                                }
                            }
                        }
                    }
                }
            } );
        }

        cv::Mat mean() const override
        {
            return normalise( sum, weight, std::max( 2, static_cast< int >( std::ceil( 2 * settings.scale ) ) ), 0.0f );
        }
    };

    // Kernel: each frame pixel near an output pixel adds to its colour there with the weight of a round Gaussian of
    // their distance, at two widths: narrow (settings.sigma) and wide (settings.sigmaWide). Where the two means
    // differ by no more than the noise of the narrow one allows, the wide one is taken (the light is even there, so
    // the more samples the better); where they differ (stars, edges), the narrow one; between, a blend. Each output
    // pixel keeps, per colour, the narrow sums of the weights, of the weighted values and of their squares, and the
    // wide sums of the weights and of the weighted values. A sample further from the running narrow mean than
    // settings.reject standard deviations (of the samples so far, and at least of the noise) is left out, once a few
    // frames are in: satellites, aircraft, cosmic rays.
    struct Kernel : Merge::Impl
    {
        static constexpr int sm_rejectAfter = 5; // frames before samples are judged
        static constexpr int sm_values = 5;      // per colour: narrow weight, value, square; wide weight, value
        cv::Mat sums;

        void add( const cv::Mat& a_frame, const cv::Matx23d& a_warp ) override
        {
            if( sums.empty() )
            {
                sums = cv::Mat::zeros( outSize, CV_MAKETYPE( CV_32F, sm_values * outChannels ) );
            }

            const double narrow = settings.sigma, wide = std::max( settings.sigmaWide, narrow );
            const int radius = std::clamp( static_cast< int >( std::ceil( 2.5 * wide ) ), 1, 3 );
            const double cutoffWide = ( radius + 0.5 ) * ( radius + 0.5 );
            const double cutoffNarrow = std::min( cutoffWide, 6.25 * narrow * narrow + 0.25 );
            const double inverseNarrow = 1.0 / ( 2 * narrow * narrow ), inverseWide = 1.0 / ( 2 * wide * wide );
            const bool judge = settings.reject > 0 && frames >= sm_rejectAfter;
            const double kappa2 = settings.reject * settings.reject;
            const NoiseModel noise = settings.noise;
            const int columns = a_frame.cols;
            const int rows = a_frame.rows;
            const int n = outChannels;
            cv::parallel_for_( cv::Range( 0, sums.rows ), [ & ]( const cv::Range& a_rows )
            {
                for( int y = a_rows.start; y < a_rows.end; y++ )
                {
                    float* s = sums.ptr< float >( y );
                    const double sy = stackY( y );
                    const double baseU = a_warp( 0, 1 ) * sy + a_warp( 0, 2 );
                    const double baseV = a_warp( 1, 1 ) * sy + a_warp( 1, 2 );
                    for( int x = 0; x < sums.cols; x++ )
                    {
                        const double sx = stackX( x );
                        const double u = a_warp( 0, 0 ) * sx + baseU;
                        const double v = a_warp( 1, 0 ) * sx + baseV;
                        const int ci = static_cast< int >( std::lround( u ) );
                        const int cj = static_cast< int >( std::lround( v ) );
                        for( int j = std::max( 0, cj - radius ); j <= std::min( rows - 1, cj + radius ); j++ )
                        {
                            const float* line = a_frame.ptr< float >( j );
                            const double dy2 = ( j - v ) * ( j - v );
                            for( int i = std::max( 0, ci - radius ); i <= std::min( columns - 1, ci + radius ); i++ )
                            {
                                const double d2 = ( i - u ) * ( i - u ) + dy2;
                                if( d2 > cutoffWide )
                                {
                                    continue;
                                }

                                const float value = line[ i ];
                                float* p = s + sm_values * ( n * x + colourAt( i, j ) );
                                if( judge && p[ 0 ] > 0 )
                                {
                                    const double m = p[ 1 ] / p[ 0 ];
                                    const double variance = std::max( p[ 2 ] / p[ 0 ] - m * m, noise.alpha * std::max( m, 0.0 ) + noise.beta );
                                    if( ( value - m ) * ( value - m ) > kappa2 * variance )
                                    {
                                        continue;
                                    }
                                }

                                if( d2 <= cutoffNarrow )
                                {
                                    const float w = static_cast< float >( std::exp( -d2 * inverseNarrow ) );
                                    p[ 0 ] += w;
                                    p[ 1 ] += w * value;
                                    p[ 2 ] += w * value * value;
                                }

                                const float w = static_cast< float >( std::exp( -d2 * inverseWide ) );
                                p[ 3 ] += w;
                                p[ 4 ] += w * value;
                            }
                        }
                    }
                }
            } );
        }

        cv::Mat mean() const override
        {
            // The blend: z, the squared difference of the means over the narrow mean's variance (the noise at the
            // wide mean over the narrow weight, which is at most the number of samples it has: so z is if anything
            // too small, and the wide mean taken a little more often); the wide mean's share exp(-z / (2 tau^2)).
            constexpr double tau = 2;
            const double inverse = 1.0 / ( 2 * tau * tau );
            const int n = outChannels;
            const NoiseModel noise = settings.noise;
            cv::Mat value( outSize, CV_MAKETYPE( CV_32F, n ) ), weight( outSize, CV_MAKETYPE( CV_32F, n ) );
            cv::parallel_for_( cv::Range( 0, outSize.height ), [ & ]( const cv::Range& a_rows )
            {
                for( int y = a_rows.start; y < a_rows.end; y++ )
                {
                    const float* s = sums.ptr< float >( y );
                    float* out = value.ptr< float >( y );
                    float* w = weight.ptr< float >( y );
                    for( int i = 0; i < outSize.width * n; i++ )
                    {
                        const float* p = s + sm_values * i;
                        if( p[ 3 ] <= 0 )
                        {
                            out[ i ] = 0;
                            w[ i ] = 0;
                            continue;
                        }

                        const double mw = p[ 4 ] / p[ 3 ];
                        double share = 1;
                        double mn = mw;
                        if( p[ 0 ] > 0 )
                        {
                            mn = p[ 1 ] / p[ 0 ];
                            const double variance = std::max( noise.alpha * std::max( mw, 0.0 ) + noise.beta, 1e-6 );
                            const double z = ( mn - mw ) * ( mn - mw ) * p[ 0 ] / variance;
                            share = std::exp( -z * inverse );
                        }

                        out[ i ] = float( share * mw + ( 1 - share ) * mn );
                        w[ i ] = 1;
                    }
                }
            } );

            return normalise( value, weight, std::max( 2, static_cast< int >( std::ceil( 2 * settings.scale ) ) ), 0.0f );
        }
    };
}

cv::Mat normalise( const cv::Mat& a_sum, const cv::Mat& a_weight, int a_block, float a_thin )
{
    const int channels = a_sum.channels();
    const int weights = a_weight.channels();
    cv::Mat coarseSum;
    cv::Mat coarseWeight;
    const cv::Size coarseSize( ( a_sum.cols + a_block - 1 ) / a_block, ( a_sum.rows + a_block - 1 ) / a_block );
    cv::resize( a_sum, coarseSum, coarseSize, 0, 0, cv::INTER_AREA );
    cv::resize( a_weight, coarseWeight, coarseSize, 0, 0, cv::INTER_AREA );
    cv::Mat mean( a_sum.size(), CV_MAKETYPE( CV_16U, channels ) );
    const float scaleX = static_cast< float >( coarseSum.cols ) / a_sum.cols;
    const float scaleY = static_cast< float >( coarseSum.rows ) / a_sum.rows;
    // The coarse grid's mean of channel c at a point (bilinear, from the cells that have weight).
    const auto coarse = [ & ]( float a_x, float a_y, int a_c )
    {
        const float fx = std::clamp( a_x * scaleX - 0.5f, 0.0f, static_cast< float >( coarseSum.cols - 1 ) );
        const float fy = std::clamp( a_y * scaleY - 0.5f, 0.0f, static_cast< float >( coarseSum.rows - 1 ) );
        const int x0 = static_cast< int >( fx );
        const int y0 = static_cast< int >( fy );
        const int x1 = std::min( x0 + 1, coarseSum.cols - 1 );
        const int y1 = std::min( y0 + 1, coarseSum.rows - 1 );
        const float ax = fx - x0;
        const float ay = fy - y0;
        float sum = 0;
        float weight = 0;
        for( int k = 0; k < 4; k++ )
        {
            const int cx = k & 1 ? x1 : x0;
            const int cy = k & 2 ? y1 : y0;
            const float f = ( k & 1 ? ax : 1 - ax ) * ( k & 2 ? ay : 1 - ay );
            sum += f * coarseSum.ptr< float >( cy )[ channels * cx + a_c ];
            weight += f * coarseWeight.ptr< float >( cy )[ weights * cx + ( weights == channels ? a_c : 0 ) ];
        }

        return weight > 0 ? sum / weight : 0.0f;
    };

    cv::parallel_for_( cv::Range( 0, a_sum.rows ), [ & ]( const cv::Range& a_rows )
    {
        for( int y = a_rows.start; y < a_rows.end; y++ )
        {
            const float* sum = a_sum.ptr< float >( y );
            const float* weight = a_weight.ptr< float >( y );
            uint16_t* out = mean.ptr< uint16_t >( y );
            for( int x = 0; x < a_sum.cols; x++ )
            {
                for( int c = 0; c < channels; c++ )
                {
                    const float w = weight[ weights * x + ( weights == channels ? c : 0 ) ];
                    const float s = sum[ channels * x + c ];
                    float value;
                    if( w > a_thin )
                    {
                        value = s / w;
                    }
                    else if( a_thin > 0 )
                    {
                        value = ( s + a_thin * coarse( x + 0.5f, y + 0.5f, c ) ) / ( w + a_thin );
                    }
                    else
                    {
                        value = coarse( x + 0.5f, y + 0.5f, c );
                    }

                    out[ channels * x + c ] = cv::saturate_cast< uint16_t >( value );
                }
            }
        }
    } );

    return mean;
}

NoiseModel estimateNoise( const cv::Mat& a_frame, const int ( *a_colours )[ 2 ] )
{
    CV_Assert( a_frame.type() == CV_32FC1 );
    // Each of the four cells of the 2x2 block a plane of its own (one colour each; for mono frames the same
    // method): a pixel less the mean of its four neighbours in the plane has 1.25 times the noise's variance where
    // the light is even. Binned by the local mean; per bin the lower quartile of the squares, so stars and edges,
    // few in each bin, count little. Then variance = alpha * level + beta,
    // fitted to the bins, leaving out the bins far above the line (structure rather than noise).
    struct Sample
    {
        float level, square;
    };

    std::vector< Sample > samples;
    const int planeW = a_frame.cols / 2, planeH = a_frame.rows / 2;
    samples.reserve( size_t( planeW ) * planeH );
    for( int cell = 0; cell < 4; cell++ )
    {
        const int oy = cell >> 1, ox = cell & 1;
        const auto at = [ & ]( int a_x, int a_y ) { return a_frame.ptr< float >( 2 * a_y + oy )[ 2 * a_x + ox ]; };
        // Every other row of the plane: plenty of samples, half the work.
        for( int y = 1; y < planeH - 1; y += 2 )
        {
            for( int x = 1; x < planeW - 1; x++ )
            {
                const float c = at( x, y );
                const float l = at( x - 1, y ), r = at( x + 1, y ), u = at( x, y - 1 ), d = at( x, y + 1 );
                const float e = c - 0.25f * ( l + r + u + d );
                samples.push_back( { ( c + l + r + u + d ) / 5.0f, e * e } );
            }
        }
    }

    (void) a_colours;
    NoiseModel model;
    if( samples.size() < 1000 )
    {
        return model;
    }

    std::sort( samples.begin(), samples.end(), []( const Sample& a, const Sample& b ) { return a.level < b.level; } );
    constexpr int sm_bins = 64;
    std::vector< double > levels, variances, counts;
    const size_t per = samples.size() / sm_bins;
    for( int b = 0; b < sm_bins; b++ )
    {
        std::vector< float > squares;
        double level = 0;
        for( size_t i = b * per; i < ( b + 1 ) * per; i++ )
        {
            squares.push_back( samples[ i ].square );
            level += samples[ i ].level;
        }

        // The lower quartile: for Gaussian noise 0.1015 of the variance (chi-squared, one degree of freedom), and
        // less swayed by stars and edges than the median.
        std::nth_element( squares.begin(), squares.begin() + squares.size() / 4, squares.end() );
        levels.push_back( level / per );
        variances.push_back( squares[ squares.size() / 4 ] / ( 0.1015 * 1.25 ) );
        counts.push_back( double( per ) );
    }

    // Bins of one level (a flat sky: many bins at nearly one brightness) are merged by the fit itself. Least squares,
    // then again without the bins more than twice the line.
    std::vector< bool > use( levels.size(), true );
    for( int pass = 0; pass < 3; pass++ )
    {
        double sw = 0, sx = 0, sy = 0, sxx = 0, sxy = 0;
        for( size_t i = 0; i < levels.size(); i++ )
        {
            if( !use[ i ] )
            {
                continue;
            }

            // Weighted by 1 / variance^2 (each bin's spread grows with its variance).
            const double w = 1.0 / std::max( variances[ i ] * variances[ i ], 1e-12 );
            sw += w;
            sx += w * levels[ i ];
            sy += w * variances[ i ];
            sxx += w * levels[ i ] * levels[ i ];
            sxy += w * levels[ i ] * variances[ i ];
        }

        const double det = sw * sxx - sx * sx;
        if( det > 1e-12 * sw * sxx )
        {
            model.alpha = std::max( 0.0, ( sw * sxy - sx * sy ) / det );
            model.beta = ( sy - model.alpha * sx ) / sw;
        }
        else
        {
            model.alpha = 0;
            model.beta = sy / sw;
        }

        // (beta may come out negative: levels with a black offset have variance alpha * (level - offset) + read
        // noise. Only the variance at the levels seen has to be positive.)
        if( model.alpha * levels.front() + model.beta <= 0 )
        {
            model.alpha = 0;
            model.beta = sy / sw;
        }

        for( size_t i = 0; i < levels.size(); i++ )
        {
            use[ i ] = variances[ i ] <= 2.0 * ( model.alpha * levels[ i ] + model.beta );
        }
    }

    return model;
}

bool mergeAvailable( MergeMethod a_method )
{
#ifdef SEPIA_WRONSKI
    (void) a_method;
    return true;
#else
    return a_method != MergeMethod::Wronski;
#endif
}

Merge::Merge( const MergeSettings& a_settings, cv::Size a_frameSize, int a_channels, const int ( *a_colours )[ 2 ] )
{
    if( !mergeAvailable( a_settings.method ) )
    {
        throw std::invalid_argument( "merge method not built in" );
    }

    if( a_settings.method != MergeMethod::Drizzle && a_channels != 1 )
    {
        throw std::invalid_argument( "only Drizzle merges colour (3-channel) frames" );
    }

    switch( a_settings.method )
    {
        case MergeMethod::Drizzle:
            m_impl = std::make_unique< Drizzle >();
            break;
        case MergeMethod::Kernel:
            m_impl = std::make_unique< Kernel >();
            break;
        case MergeMethod::Wronski:
            m_impl = makeWronski();
            break;
    }

    Impl& m = *m_impl;
    m.settings = a_settings;
    m.settings.scale = std::max( 1.0, a_settings.scale );
    m.frameSize = a_frameSize;
    m.outSize = cv::Size( static_cast< int >( std::lround( a_frameSize.width * m.settings.scale ) ),
                          static_cast< int >( std::lround( a_frameSize.height * m.settings.scale ) ) );
    m.inChannels = a_channels;
    m.bayer = a_channels == 1 && a_colours != nullptr;
    if( m.bayer )
    {
        for( int r = 0; r < 2; r++ )
        {
            for( int c = 0; c < 2; c++ )
            {
                m.colours[ r ][ c ] = a_colours[ r ][ c ];
            }
        }
    }

    m.outChannels = m.bayer || a_channels == 3 ? 3 : 1;
}

Merge::~Merge() = default;

void Merge::add( const cv::Mat& a_frame, const cv::Matx23d& a_warp )
{
    Impl& m = *m_impl;
    CV_Assert( a_frame.depth() == CV_32F && a_frame.channels() == m.inChannels && a_frame.size() == m.frameSize );
    if( m.frames == 0 && !m.settings.noise.valid() && a_frame.channels() == 1 )
    {
        m.settings.noise = estimateNoise( a_frame, m.bayer ? m.colours : nullptr );
    }

    m.add( a_frame, a_warp );
    m.frames++;
}

cv::Mat Merge::mean() const
{
    return m_impl->mean();
}

cv::Size Merge::size() const
{
    return m_impl->outSize;
}

int Merge::frames() const
{
    return m_impl->frames;
}

const NoiseModel& Merge::noise() const
{
    return m_impl->settings.noise;
}

const MergeSettings& Merge::settings() const
{
    return m_impl->settings;
}

#ifndef SEPIA_WRONSKI
std::unique_ptr< Merge::Impl > makeWronski()
{
    return nullptr;
}
#endif
