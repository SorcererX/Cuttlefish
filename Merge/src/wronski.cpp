// Wronski et al.'s merge ("Handheld multi-frame super-resolution", ACM TOG 38, 2019), written from the paper and
// from the detailed description of J. Lafenetre, G. Facciolo and T. Eboli, "Implementing handheld burst
// super-resolution", IPOL 13 (2023), https://doi.org/10.5201/ipol.2023.460 (whose corrected kernel shapes, threshold
// form (15), parameters, Monte Carlo noise curves and reference-frame accumulation are used here).
//
// PATENT: this method is the subject of US patent 12,182,967 (Google LLC; adjusted expiry 2 December 2040) and of
// related patents in other countries. It is only compiled with SEPIA_WRONSKI.
//
// Differences from the paper, for frames aligned by the stacker (a shift and a turn per frame, from the stars):
// - no tile-wise optical flow, so the motion-dependent robustness scale is always s2 (there is no local motion);
// - the robustness is computed on each frame's half-size grid and looked up nearest, without Dodgson resampling;
// - the threshold for falling back to the reference frame alone (Rmax, 8) is lowered while fewer than 17 frames are
//   in, to (frames - 1) / 2: a live stack is shown from its first frames, which a burst of 20 never is.

#include "mergeimpl.h"

#include <opencv2/core/utility.hpp>
#include <opencv2/imgproc.hpp>

#include <algorithm>
#include <cmath>
#include <random>
#include <vector>

#ifdef SEPIA_WRONSKI

namespace
{
    // Noise-independent parameters (IPOL section 2.3).
    constexpr double sm_kStretch = 4;
    constexpr double sm_kShrink = 2;
    constexpr double sm_t = 0.12;
    constexpr double sm_s2 = 12;
    constexpr double sm_rMax = 8;
    constexpr double sm_c = 8;
    constexpr int sm_levels = 256;

    struct Wronski : Merge::Impl
    {
        // Set from the reference frame's signal-to-noise ratio.
        double kDetail = 0.3, kDenoise = 4, dTh = 0.76, dTr = 1.1;
        // Expected local standard deviation and mean difference of two 3x3 patches of even light, by level, for a
        // guide value that is the mean of 1, 2 or 4 pixels (index 0, 1, 2).
        std::vector< float > sigmaT[ 3 ], dT[ 3 ];
        int guideChannels = 1;
        int kind[ 3 ] = { 2, 2, 2 }; // per guide channel: index into the curves
        cv::Mat num, den;
        mutable cv::Mat rc; // accumulated robustness, per output pixel (only add() changes it)
        cv::Mat reference, referenceOmega, referenceMean;

        static int kindOf( int a_count )
        {
            return a_count <= 1 ? 0 : a_count == 2 ? 1 : 2;
        }

        float curve( const std::vector< float >& a_curve, float a_level ) const
        {
            const float f = std::clamp( a_level / float( settings.white ) * ( sm_levels - 1 ), 0.0f, float( sm_levels - 1 ) );
            const int i = std::min( static_cast< int >( f ), sm_levels - 2 );
            return a_curve[ i ] + ( f - i ) * ( a_curve[ i + 1 ] - a_curve[ i ] );
        }

        // IPOL algorithm 10: Monte Carlo curves of the expected statistics, with clipping at 0 and white.
        void noiseCurves()
        {
            const NoiseModel noise = settings.noise;
            const double white = settings.white;
            for( int k = 0; k < 3; k++ )
            {
                sigmaT[ k ].assign( sm_levels, 0 );
                dT[ k ].assign( sm_levels, 0 );
            }

            cv::parallel_for_( cv::Range( 0, sm_levels ), [ & ]( const cv::Range& a_range )
            {
                for( int l = a_range.start; l < a_range.end; l++ )
                {
                    std::mt19937 rng( 1234 + l );
                    const double level = white * l / ( sm_levels - 1 );
                    std::normal_distribution< double > gauss( 0, std::sqrt( std::max( noise.alpha * level + noise.beta, 1e-12 ) ) );
                    constexpr int trials = 500;
                    for( int k = 0; k < 3; k++ )
                    {
                        const int count = k == 0 ? 1 : k == 1 ? 2 : 4;
                        double sigma = 0, d = 0;
                        for( int t = 0; t < trials; t++ )
                        {
                            double mean[ 2 ] = {};
                            for( int p = 0; p < 2; p++ )
                            {
                                double s = 0, s2 = 0;
                                for( int i = 0; i < 9; i++ )
                                {
                                    double g = 0;
                                    for( int c = 0; c < count; c++ )
                                    {
                                        g += std::clamp( level + gauss( rng ), 0.0, white );
                                    }

                                    g /= count;
                                    s += g;
                                    s2 += g * g;
                                }

                                mean[ p ] = s / 9;
                                sigma += std::sqrt( std::max( s2 / 9 - mean[ p ] * mean[ p ], 0.0 ) );
                            }

                            d += std::abs( mean[ 0 ] - mean[ 1 ] );
                        }

                        sigmaT[ k ][ l ] = float( sigma / ( 2 * trials ) );
                        dT[ k ][ l ] = float( d / trials );
                    }
                }
            } );
        }

        // The guide: per 2x2 block, its colours (greens averaged) or, for mono frames, their mean.
        cv::Mat guide( const cv::Mat& a_frame ) const
        {
            const int w = a_frame.cols / 2, h = a_frame.rows / 2;
            cv::Mat g( h, w, CV_MAKETYPE( CV_32F, guideChannels ) );
            for( int y = 0; y < h; y++ )
            {
                const float* r0 = a_frame.ptr< float >( 2 * y );
                const float* r1 = a_frame.ptr< float >( 2 * y + 1 );
                float* out = g.ptr< float >( y );
                for( int x = 0; x < w; x++ )
                {
                    const float v[ 2 ][ 2 ] = { { r0[ 2 * x ], r0[ 2 * x + 1 ] }, { r1[ 2 * x ], r1[ 2 * x + 1 ] } };
                    if( bayer )
                    {
                        float sum[ 3 ] = {};
                        int count[ 3 ] = {};
                        for( int r = 0; r < 2; r++ )
                        {
                            for( int c = 0; c < 2; c++ )
                            {
                                sum[ colours[ r ][ c ] ] += v[ r ][ c ];
                                count[ colours[ r ][ c ] ]++;
                            }
                        }

                        for( int c = 0; c < 3; c++ )
                        {
                            out[ 3 * x + c ] = count[ c ] ? sum[ c ] / count[ c ] : 0.0f;
                        }
                    }
                    else
                    {
                        out[ x ] = 0.25f * ( v[ 0 ][ 0 ] + v[ 0 ][ 1 ] + v[ 1 ][ 0 ] + v[ 1 ][ 1 ] );
                    }
                }
            }

            return g;
        }

        // The 3x3 local mean and standard deviation of each guide channel.
        void localStatistics( const cv::Mat& a_guide, cv::Mat& a_mean, cv::Mat& a_std ) const
        {
            cv::Mat squares;
            cv::boxFilter( a_guide, a_mean, CV_32F, cv::Size( 3, 3 ), cv::Point( -1, -1 ), true, cv::BORDER_REPLICATE );
            cv::boxFilter( a_guide.mul( a_guide ), squares, CV_32F, cv::Size( 3, 3 ), cv::Point( -1, -1 ), true, cv::BORDER_REPLICATE );
            cv::Mat variance = squares - a_mean.mul( a_mean );
            cv::max( variance, 0.0, variance );
            cv::sqrt( variance, a_std );
        }

        // IPOL algorithm 5: the kernels' covariances, on the half-size grid (Omega_00, Omega_01, Omega_11).
        cv::Mat omega( const cv::Mat& a_frame ) const
        {
            const NoiseModel noise = settings.noise;
            const int w = a_frame.cols / 2, h = a_frame.rows / 2;
            // The generalised Anscombe transform (noise of about 1 at every level), then the 2x2 means.
            cv::Mat g( h, w, CV_32F );
            const double alpha = noise.alpha, beta = noise.beta;
            const auto gat = [ & ]( float a_v ) -> float
            {
                if( alpha <= 0 )
                {
                    return float( a_v / std::sqrt( std::max( beta, 1e-12 ) ) );
                }

                return float( 2.0 / alpha * std::sqrt( std::max( alpha * a_v + 0.375 * alpha * alpha + beta, 0.0 ) ) );
            };

            for( int y = 0; y < h; y++ )
            {
                const float* r0 = a_frame.ptr< float >( 2 * y );
                const float* r1 = a_frame.ptr< float >( 2 * y + 1 );
                float* out = g.ptr< float >( y );
                for( int x = 0; x < w; x++ )
                {
                    out[ x ] = 0.25f * ( gat( r0[ 2 * x ] ) + gat( r0[ 2 * x + 1 ] ) + gat( r1[ 2 * x ] ) + gat( r1[ 2 * x + 1 ] ) );
                }
            }

            // Gradients at the corners of the grey pixels: the forward differences (halved), averaged in pairs.
            cv::Mat jx = cv::Mat::zeros( std::max( h - 1, 1 ), std::max( w - 1, 1 ), CV_32F ), jy = jx.clone();
            for( int i = 0; i + 1 < h; i++ )
            {
                const float* a = g.ptr< float >( i );
                const float* b = g.ptr< float >( i + 1 );
                float* ox = jx.ptr< float >( i );
                float* oy = jy.ptr< float >( i );
                for( int j = 0; j + 1 < w; j++ )
                {
                    const float gx0 = 0.5f * ( a[ j + 1 ] - a[ j ] ), gx1 = 0.5f * ( b[ j + 1 ] - b[ j ] );
                    const float gy0 = 0.5f * ( b[ j ] - a[ j ] ), gy1 = 0.5f * ( b[ j + 1 ] - a[ j + 1 ] );
                    ox[ j ] = 0.5f * ( gx0 + gx1 );
                    oy[ j ] = 0.5f * ( gy0 + gy1 );
                }
            }

            cv::Mat result( h, w, CV_32FC3 );
            cv::parallel_for_( cv::Range( 0, h ), [ & ]( const cv::Range& a_rows )
            {
                for( int y = a_rows.start; y < a_rows.end; y++ )
                {
                    float* out = result.ptr< float >( y );
                    for( int x = 0; x < w; x++ )
                    {
                        // The structure tensor from the four corners of the pixel.
                        double a = 0, b = 0, c = 0;
                        for( int cy = y - 1; cy <= y; cy++ )
                        {
                            for( int cx = x - 1; cx <= x; cx++ )
                            {
                                if( cy >= 0 && cx >= 0 && cy < h - 1 && cx < w - 1 )
                                {
                                    const double gx = jx.at< float >( cy, cx ), gy = jy.at< float >( cy, cx );
                                    a += gx * gx;
                                    b += gx * gy;
                                    c += gy * gy;
                                }
                            }
                        }

                        const double half = 0.5 * ( a + c ), root = std::sqrt( 0.25 * ( a - c ) * ( a - c ) + b * b );
                        const double l1 = half + root, l2 = std::max( half - root, 0.0 );
                        // e1: the eigenvector of l1, across an edge.
                        double ex = 1, ey = 0;
                        if( std::abs( b ) > 1e-12 )
                        {
                            ex = b;
                            ey = l1 - a;
                        }
                        else if( c > a )
                        {
                            ex = 0;
                            ey = 1;
                        }

                        const double norm = std::hypot( ex, ey );
                        ex /= norm;
                        ey /= norm;
                        const double anisotropy = l1 + l2 > 0 ? 1 + std::sqrt( ( l1 - l2 ) / ( l1 + l2 ) ) : 1;
                        const double denoise = std::clamp( 1 - std::sqrt( l1 ) / dTr + dTh, 0.0, 1.0 );
                        const double f1 = anisotropy > 1.9 ? 1 / sm_kShrink : 1;
                        const double f2 = anisotropy > 1.9 ? sm_kStretch : 1;
                        const double k1 = kDetail * ( ( 1 - denoise ) * f1 + denoise * kDenoise );
                        const double k2 = kDetail * ( ( 1 - denoise ) * f2 + denoise * kDenoise );
                        // Omega = k1^2 e1 e1' + k2^2 e2 e2', e2 = (-ey, ex).
                        out[ 3 * x ] = float( k1 * k1 * ex * ex + k2 * k2 * ey * ey );
                        out[ 3 * x + 1 ] = float( ( k1 * k1 - k2 * k2 ) * ex * ey );
                        out[ 3 * x + 2 ] = float( k1 * k1 * ey * ey + k2 * k2 * ex * ex );
                    }
                }
            } );

            return result;
        }

        // Bilinear on a half-size grid at frame position (a_u, a_v) (grid pixel (q) centred at 2q + 0.5).
        template< int a_cn >
        void sampleHalf( const cv::Mat& a_grid, double a_u, double a_v, float* a_out ) const
        {
            const double gx = std::clamp( ( a_u - 0.5 ) / 2, 0.0, double( a_grid.cols - 1 ) );
            const double gy = std::clamp( ( a_v - 0.5 ) / 2, 0.0, double( a_grid.rows - 1 ) );
            const int x0 = static_cast< int >( gx ), y0 = static_cast< int >( gy );
            const int x1 = std::min( x0 + 1, a_grid.cols - 1 ), y1 = std::min( y0 + 1, a_grid.rows - 1 );
            const float ax = float( gx - x0 ), ay = float( gy - y0 );
            const float* p00 = a_grid.ptr< float >( y0 ) + a_cn * x0;
            const float* p01 = a_grid.ptr< float >( y0 ) + a_cn * x1;
            const float* p10 = a_grid.ptr< float >( y1 ) + a_cn * x0;
            const float* p11 = a_grid.ptr< float >( y1 ) + a_cn * x1;
            for( int c = 0; c < a_cn; c++ )
            {
                a_out[ c ] = ( 1 - ay ) * ( ( 1 - ax ) * p00[ c ] + ax * p01[ c ] ) + ay * ( ( 1 - ax ) * p10[ c ] + ax * p11[ c ] );
            }
        }

        // IPOL algorithm 6: the robustness of frame a_frame (warp a_warp), on its half-size grid.
        cv::Mat robustness( const cv::Mat& a_frame, const cv::Matx23d& a_warp ) const
        {
            const cv::Mat g = guide( a_frame );
            cv::Mat mean, std;
            localStatistics( g, mean, std );
            cv::Matx23d inverse;
            cv::invertAffineTransform( a_warp, inverse );
            cv::Mat r( g.size(), CV_32F );
            const int gc = guideChannels;
            cv::parallel_for_( cv::Range( 0, g.rows ), [ & ]( const cv::Range& a_rows )
            {
                for( int y = a_rows.start; y < a_rows.end; y++ )
                {
                    const float* m = mean.ptr< float >( y );
                    const float* s = std.ptr< float >( y );
                    float* out = r.ptr< float >( y );
                    for( int x = 0; x < g.cols; x++ )
                    {
                        const double u = 2 * x + 0.5, v = 2 * y + 0.5;
                        const double px = inverse( 0, 0 ) * u + inverse( 0, 1 ) * v + inverse( 0, 2 );
                        const double py = inverse( 1, 0 ) * u + inverse( 1, 1 ) * v + inverse( 1, 2 );
                        if( px < -1 || py < -1 || px > frameSize.width || py > frameSize.height )
                        {
                            out[ x ] = 1;
                            continue;
                        }

                        float reference[ 3 ];
                        if( gc == 3 )
                        {
                            sampleHalf< 3 >( referenceMean, px, py, reference );
                        }
                        else
                        {
                            sampleHalf< 1 >( referenceMean, px, py, reference );
                        }

                        double d2 = 0, sigma2 = 0;
                        for( int c = 0; c < gc; c++ )
                        {
                            const float level = m[ gc * x + c ];
                            const double dp = std::abs( level - reference[ c ] );
                            const double st = curve( sigmaT[ kind[ c ] ], level ), dt = curve( dT[ kind[ c ] ], level );
                            const double sc = std::max( double( s[ gc * x + c ] ), st );
                            const double dc = dp * dp + dt * dt > 0 ? dp * dp * dp / ( dp * dp + dt * dt ) : 0;
                            d2 += dc * dc;
                            sigma2 += sc * sc;
                        }

                        out[ x ] = sigma2 > 0 ? float( std::clamp( sm_s2 * std::exp( -d2 / sigma2 ) - sm_t, 0.0, 1.0 ) ) : 1.0f;
                    }
                }
            } );

            // The most pessimistic over 5x5.
            cv::erode( r, r, cv::Mat::ones( 5, 5, CV_8U ), cv::Point( -1, -1 ), 1, cv::BORDER_REPLICATE );
            return r;
        }

        // IPOL algorithms 4 and 11: a frame's samples into the accumulators. a_r: its robustness (null: the reference,
        // weighted 1, with the kernel widened and the others' sums dropped where the accumulated robustness is low).
        void accumulate( const cv::Mat& a_frame, const cv::Mat& a_omega, const cv::Matx23d& a_warp, const cv::Mat* a_r, cv::Mat& a_num,
                         cv::Mat& a_den, double a_rMax ) const
        {
            const int n = outChannels;
            const int columns = a_frame.cols, rows = a_frame.rows;
            cv::parallel_for_( cv::Range( 0, a_num.rows ), [ & ]( const cv::Range& a_rows )
            {
                for( int y = a_rows.start; y < a_rows.end; y++ )
                {
                    float* nu = a_num.ptr< float >( y );
                    float* de = a_den.ptr< float >( y );
                    float* acc = rc.ptr< float >( y );
                    const double sy = stackY( y );
                    for( int x = 0; x < a_num.cols; x++ )
                    {
                        const double sx = stackX( x );
                        const double u = a_warp( 0, 0 ) * sx + a_warp( 0, 1 ) * sy + a_warp( 0, 2 );
                        const double v = a_warp( 1, 0 ) * sx + a_warp( 1, 1 ) * sy + a_warp( 1, 2 );
                        float o[ 3 ];
                        sampleHalf< 3 >( a_omega, u, v, o );
                        double a = o[ 0 ], b = o[ 1 ], c = o[ 2 ];
                        float r = 1;
                        int radius = 1;
                        if( a_r )
                        {
                            const int qx = std::clamp( static_cast< int >( std::lround( ( u - 0.5 ) / 2 ) ), 0, a_r->cols - 1 );
                            const int qy = std::clamp( static_cast< int >( std::lround( ( v - 0.5 ) / 2 ) ), 0, a_r->rows - 1 );
                            r = a_r->at< float >( qy, qx );
                            acc[ x ] += r;
                        }
                        else if( acc[ x ] < a_rMax )
                        {
                            // Too few frames here: the reference alone, smoothed more widely.
                            for( int k = 0; k < n; k++ )
                            {
                                nu[ n * x + k ] = 0;
                                de[ n * x + k ] = 0;
                            }

                            a *= sm_c;
                            b *= sm_c;
                            c *= sm_c;
                            radius = 2;
                        }

                        if( r <= 0 )
                        {
                            continue;
                        }

                        // The inverse of Omega, for exp(-d' Omega^-1 d / 2).
                        const double det = std::max( a * c - b * b, 1e-12 );
                        const double ia = c / det, ib = -b / det, ic = a / det;
                        const int ci = static_cast< int >( std::lround( u ) ), cj = static_cast< int >( std::lround( v ) );
                        for( int j = std::max( 0, cj - radius ); j <= std::min( rows - 1, cj + radius ); j++ )
                        {
                            const float* line = a_frame.ptr< float >( j );
                            const double dy = j - v;
                            for( int i = std::max( 0, ci - radius ); i <= std::min( columns - 1, ci + radius ); i++ )
                            {
                                const double dx = i - u;
                                const float w = r * float( std::exp( -0.5 * ( ia * dx * dx + 2 * ib * dx * dy + ic * dy * dy ) ) );
                                const int colour = colourAt( i, j );
                                nu[ n * x + colour ] += w * line[ i ];
                                de[ n * x + colour ] += w;
                            }
                        }
                    }
                }
            } );
        }

        void add( const cv::Mat& a_frame, const cv::Matx23d& a_warp ) override
        {
            if( frames == 0 )
            {
                guideChannels = bayer ? 3 : 1;
                if( bayer )
                {
                    int count[ 3 ] = {};
                    for( int r = 0; r < 2; r++ )
                    {
                        for( int c = 0; c < 2; c++ )
                        {
                            count[ colours[ r ][ c ] ]++;
                        }
                    }

                    for( int c = 0; c < 3; c++ )
                    {
                        kind[ c ] = kindOf( count[ c ] );
                    }
                }
                else
                {
                    kind[ 0 ] = kindOf( 4 );
                }

                noiseCurves();
                // The parameters by the signal-to-noise ratio at the mean level, from 6 to 30 (IPOL equation 24).
                const double level = cv::mean( a_frame )[ 0 ];
                const double snr = std::clamp( level / std::sqrt( std::max( settings.noise.alpha * level + settings.noise.beta, 1e-12 ) ), 6.0, 30.0 );
                const double f = ( snr - 6 ) / 24;
                // (In frame pixels: tested against half-size grid pixels, these gave sharper results.)
                kDetail = 0.33 + f * ( 0.25 - 0.33 );
                kDenoise = 5.0 + f * ( 3.0 - 5.0 );
                dTh = 0.81 + f * ( 0.71 - 0.81 );
                dTr = 1.24 + f * ( 1.0 - 1.24 );

                num = cv::Mat::zeros( outSize, CV_MAKETYPE( CV_32F, outChannels ) );
                den = num.clone();
                rc = cv::Mat::zeros( outSize, CV_32F );
                reference = a_frame.clone();
                referenceOmega = omega( a_frame );
                cv::Mat std;
                localStatistics( guide( a_frame ), referenceMean, std );
                (void) a_warp; // the reference's warp is the identity
                return;
            }

            const cv::Mat r = robustness( a_frame, a_warp );
            const cv::Mat o = omega( a_frame );
            accumulate( a_frame, o, a_warp, &r, num, den, 0 );
        }

        cv::Mat mean() const override
        {
            cv::Mat n = num.clone(), d = den.clone();
            const double rMax = std::min( sm_rMax, 0.5 * ( frames - 1 ) );
            accumulate( reference, referenceOmega, cv::Matx23d( 1, 0, 0, 0, 1, 0 ), nullptr, n, d, rMax );
            return normalise( n, d, std::max( 2, static_cast< int >( std::ceil( 2 * settings.scale ) ) ), 0.0f );
        }
    };
}

std::unique_ptr< Merge::Impl > makeWronski()
{
    return std::make_unique< Wronski >();
}

#endif
