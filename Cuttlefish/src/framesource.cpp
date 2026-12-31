#include "framesource.h"
#include "demosaic.h"
#include <algorithm>
#include <chrono>
#include <cmath>
#include <linux/videodev2.h>
#include <opencv2/imgproc.hpp>
#include <optional>
#include <sepia/reader.h>
#include <sys/stat.h>

namespace
{
    using Clock = std::chrono::steady_clock;

    // OpenCV's Bayer codes come in groups of four, BG, GB, RG, GR, named by the second row's second and third
    // pixels: a sensor starting with R G (RGGB) is cv::COLOR_BayerBG*. Unknown formats are taken as RGGB.
    int bayerOffset( uint32_t a_fourcc )
    {
        switch( a_fourcc )
        {
            case V4L2_PIX_FMT_SGRBG8:
            case V4L2_PIX_FMT_SGRBG16:
                return 1; // GB
            case V4L2_PIX_FMT_SBGGR8:
            case V4L2_PIX_FMT_SBGGR16:
                return 2; // RG
            case V4L2_PIX_FMT_SGBRG8:
            case V4L2_PIX_FMT_SGBRG16:
                return 3; // GR
            default:
                return 0; // BG
        }
    }

    // The pattern for the Demosaic library, from bayerOffset's order.
    BayerPattern bayerPattern( uint32_t a_fourcc )
    {
        static const BayerPattern sm_patterns[] = { BayerPattern::RGGB, BayerPattern::GRBG, BayerPattern::BGGR, BayerPattern::GBRG };
        return sm_patterns[ bayerOffset( a_fourcc ) ];
    }

    bool isMono( uint32_t a_fourcc )
    {
        return a_fourcc == V4L2_PIX_FMT_GREY || a_fourcc == V4L2_PIX_FMT_Y16;
    }

    // The colour of each sample of a 2x2 Bayer block (0 red, 1 green, 2 blue), in row order.
    const std::array< int, 4 >& bayerChannels( uint32_t a_fourcc )
    {
        static const std::array< int, 4 > sm_layouts[] = {
            { 0, 1, 1, 2 }, // RGGB
            { 1, 0, 2, 1 }, // GRBG
            { 2, 1, 1, 0 }, // BGGR
            { 1, 2, 0, 1 }  // GBRG
        };

        return sm_layouts[ bayerOffset( a_fourcc ) ];
    }

    // Counts about a million samples of a_raw at every level (in a_counts, one block of levels per histogram) and
    // derives a_levels from them. T is uint8_t or uint16_t.
    template< typename T >
    void analyse( const cv::Mat& a_raw, uint32_t a_fourcc, uint32_t a_saturation, std::vector< uint32_t >& a_counts, Levels& a_levels )
    {
        constexpr size_t sm_levels = size_t( 1 ) << ( 8 * sizeof( T ) );
        const int channels = a_raw.channels();
        const bool bayer = channels == 1 && !isMono( a_fourcc );
        const int histograms = channels == 1 && !bayer ? 1 : 3;
        a_counts.assign( sm_levels * histograms, 0 );

        // The histogram of each sample: by its place in the 2x2 Bayer block, or by its channel.
        std::array< int, 4 > target{ 0, 0, 0, 0 };
        if( bayer )
        {
            target = bayerChannels( a_fourcc );
        }
        else if( channels >= 3 )
        {
            target = a_fourcc == V4L2_PIX_FMT_RGB24 ? std::array< int, 4 >{ 0, 1, 2, 0 } : std::array< int, 4 >{ 2, 1, 0, 0 };
        }

        // Rows and columns in pairs, so each place of a Bayer block is sampled.
        const int step = 2 * std::max( 1, static_cast< int >( std::sqrt( double( a_raw.total() ) / 1000000 ) ) );
        uint32_t bits = 0;
        uint32_t highest = 0;
        for( int y = 0; y < a_raw.rows; y += step )
        {
            for( int dy = 0; dy < 2 && y + dy < a_raw.rows; dy++ )
            {
                const T* row = a_raw.ptr< T >( y + dy );
                for( int x = 0; x < a_raw.cols; x += step )
                {
                    for( int dx = 0; dx < 2 && x + dx < a_raw.cols; dx++ )
                    {
                        for( int c = 0; c < std::min( channels, 3 ); c++ )
                        {
                            const uint32_t value = row[ ( x + dx ) * channels + c ];
                            const int histogram = channels == 1 ? target[ dy * 2 + dx ] : target[ c ];
                            a_counts[ histogram * sm_levels + value ]++;
                            bits |= value;
                            highest = std::max( highest, value );
                        }
                    }
                }
            }
        }

        // The highest value the bits in use hold: 16-bit images often carry fewer bits in their high bits.
        const uint32_t lowest = bits & ( ~bits + 1 );
        a_levels.m_clip = sizeof( T ) == 1 || bits == 0 ? uint32_t( sm_levels - 1 ) : uint32_t( 0xffff & ~( lowest - 1 ) );
        // A level given by the user (e.g. for camera processing that uses every bit) replaces it.
        if( a_saturation > 0 )
        {
            a_levels.m_clip = std::min( a_saturation, uint32_t( sm_levels - 1 ) );
        }

        // The histogram ends at the power of two above the highest sample (e.g. 1024 for 10 bits in the low bits).
        uint32_t top = 256;
        while( top <= highest )
        {
            top <<= 1;
        }

        a_levels.m_top = top;
        a_levels.m_bins.assign( histograms, {} );
        a_levels.m_mean.assign( histograms, 0.0 );
        uint64_t total = 0;
        uint64_t clipped = 0;
        for( int h = 0; h < histograms; h++ )
        {
            const uint32_t* counts = &a_counts[ h * sm_levels ];
            uint64_t samples = 0;
            double sum = 0;
            for( uint32_t value = 0; value < top; value++ )
            {
                a_levels.m_bins[ h ][ uint64_t( value ) * Levels::sm_bins / top ] += static_cast< float >( counts[ value ] );
                samples += counts[ value ];
                sum += double( value ) * counts[ value ];
                if( value >= a_levels.m_clip )
                {
                    clipped += counts[ value ];
                }
            }

            a_levels.m_mean[ h ] = samples ? sum / samples : 0.0;
            total += samples;
        }

        a_levels.m_clippedPercent = total ? 100.0 * clipped / total : 0.0;
        a_levels.m_valid = true;
    }

    // The levels below which 0.1 % and above which 0.1 % of the samples lie, from about 500 000 samples of
    // all channels. T is uint8_t or uint16_t.
    template< typename T >
    std::pair< uint32_t, uint32_t > stretchLevels( const cv::Mat& a_image )
    {
        const size_t total = a_image.total() * a_image.channels();
        const size_t step = std::max< size_t >( 1, total / 500000 );
        std::vector< uint32_t > histogram( size_t( 1 ) << ( 8 * sizeof( T ) ), 0 );
        const T* values = reinterpret_cast< const T* >( a_image.data );
        size_t samples = 0;
        for( size_t i = 0; i < total; i += step )
        {
            histogram[ values[ i ] ]++;
            samples++;
        }

        const size_t below = samples / 1000;
        size_t sum = 0;
        uint32_t black = 0;
        while( black + 1 < histogram.size() && sum + histogram[ black ] <= below )
        {
            sum += histogram[ black++ ];
        }

        sum = 0;
        uint32_t white = static_cast< uint32_t >( histogram.size() - 1 );
        while( white > black && sum + histogram[ white ] <= below )
        {
            sum += histogram[ white-- ];
        }

        // At least 8 levels (8-bit) or 32 (16-bit) around the middle: dark images may use only two or three
        // values, which would show as pure black and white.
        const uint32_t span = sizeof( T ) == 1 ? 8 : 32;
        if( white - black < span )
        {
            const uint32_t top = static_cast< uint32_t >( histogram.size() - 1 );
            const uint32_t middle = ( black + white ) / 2;
            black = middle > span / 2 ? middle - span / 2 : 0;
            white = std::min( top, black + span );
            black = white - span;
        }

        return { black, white };
    }

    // The histogram of each sample: by its place in a 2x2 Bayer block (row order) for Bayer images, else by its
    // channel (grey images have one histogram).
    std::array< int, 4 > histogramOf( uint32_t a_fourcc, int a_channels )
    {
        if( a_channels == 1 )
        {
            return isMono( a_fourcc ) ? std::array< int, 4 >{ 0, 0, 0, 0 } : bayerChannels( a_fourcc );
        }

        return a_fourcc == V4L2_PIX_FMT_RGB24 ? std::array< int, 4 >{ 0, 1, 2, 0 } : std::array< int, 4 >{ 2, 1, 0, 0 };
    }

    // The level below and above which half the samples of a histogram lie.
    uint32_t medianOf( const std::vector< uint32_t >& a_counts, uint64_t a_samples )
    {
        uint64_t below = 0;
        for( uint32_t value = 0; value < a_counts.size(); value++ )
        {
            below += a_counts[ value ];
            if( below * 2 >= a_samples )
            {
                return value;
            }
        }

        return 0;
    }

    // A grey image's background (its median) and noise: the larger of the scaled median absolute deviation and the
    // RMS of the samples below the background (the deviation is 0 for nearly black images with few levels).
    struct Background
    {
        uint32_t m_level = 0;
        double m_noise = 0;
        uint32_t m_peak = 0;
    };

    Background backgroundOf( const std::vector< uint32_t >& a_counts, uint64_t a_samples )
    {
        Background result;
        result.m_level = medianOf( a_counts, a_samples );
        uint64_t within = a_counts[ result.m_level ];
        uint32_t deviation = 0;
        while( within * 2 < a_samples )
        {
            deviation++;
            within += ( result.m_level >= deviation ? a_counts[ result.m_level - deviation ] : 0 ) +
                      ( result.m_level + deviation < a_counts.size() ? a_counts[ result.m_level + deviation ] : 0 );
        }

        double squares = 0;
        uint64_t lower = 0;
        for( uint32_t value = 0; value < a_counts.size(); value++ )
        {
            if( a_counts[ value ] == 0 )
            {
                continue;
            }

            result.m_peak = value;
            if( value <= result.m_level )
            {
                squares += double( result.m_level - value ) * ( result.m_level - value ) * a_counts[ value ];
                lower += a_counts[ value ];
            }
        }

        result.m_noise = std::max( { 1.4826 * deviation, lower ? std::sqrt( squares / lower ) : 0.0, 0.5 } );
        return result;
    }

    // A group of connected pixels (a_label in a_work.m_labels, within a_box) as a star: its flux above a_background,
    // its centre and its half-flux radius, in the grey image's pixels.
    struct Star
    {
        double m_flux = 0;
        cv::Point2d m_centre;
        double m_hfr = 0;
    };

    Star starOf( const RegionWork& a_work, const cv::Rect& a_box, int a_label, double a_background )
    {
        const cv::Mat& grey = a_work.m_grey;
        // Weighted by the brightness above the background.
        const auto forEachPixel = [ & ]( auto a_use )
        {
            for( int y = a_box.y; y < a_box.br().y; y++ )
            {
                const float* row = grey.ptr< float >( y );
                const int* labels = a_work.m_labels.ptr< int >( y );
                for( int x = a_box.x; x < a_box.br().x; x++ )
                {
                    if( labels[ x ] == a_label )
                    {
                        a_use( x, y, row[ x ] - a_background );
                    }
                }
            }
        };

        Star star;
        double sumX = 0;
        double sumY = 0;
        forEachPixel( [ & ]( int a_x, int a_y, double a_signal )
        {
            star.m_flux += a_signal;
            sumX += a_signal * a_x;
            sumY += a_signal * a_y;
        } );
        if( star.m_flux <= 0 )
        {
            return star;
        }

        star.m_centre = cv::Point2d( sumX / star.m_flux, sumY / star.m_flux );
        double radius = 0;
        forEachPixel( [ & ]( int a_x, int a_y, double a_signal )
        { radius += a_signal * std::hypot( a_x - star.m_centre.x, a_y - star.m_centre.y ); } );
        star.m_hfr = radius / star.m_flux;
        return star;
    }

    cv::Rect boxOf( const RegionWork& a_work, int a_label )
    {
        const cv::Mat& stats = a_work.m_componentStats;
        return cv::Rect( stats.at< int >( a_label, cv::CC_STAT_LEFT ), stats.at< int >( a_label, cv::CC_STAT_TOP ),
                         stats.at< int >( a_label, cv::CC_STAT_WIDTH ), stats.at< int >( a_label, cv::CC_STAT_HEIGHT ) );
    }

    // The focus values of the grey region (each pixel standing for a_scale x a_scale image pixels at a_origin), with
    // a_greyCounts its histogram.
    void measureFocus( const std::vector< uint32_t >& a_greyCounts, double a_scale, const cv::Point2d& a_origin,
                       RegionWork& a_work, RegionStats& a_stats )
    {
        const cv::Mat& grey = a_work.m_grey;
        // Contrast: the mean squared gradient relative to the squared mean brightness.
        cv::Sobel( grey, a_work.m_gradientX, CV_32F, 1, 0 );
        cv::Sobel( grey, a_work.m_gradientY, CV_32F, 0, 1 );
        const double brightness = cv::mean( grey )[ 0 ];
        const double energy = ( a_work.m_gradientX.dot( a_work.m_gradientX ) + a_work.m_gradientY.dot( a_work.m_gradientY ) ) / double( grey.total() );
        a_stats.m_contrast = brightness > 0 ? energy / ( brightness * brightness ) : 0.0;
        if( grey.total() < 9 )
        {
            return;
        }

        const uint64_t samples = grey.total();
        const Background background = backgroundOf( a_greyCounts, samples );
        const double noise = background.m_noise;
        if( background.m_peak - background.m_level < 8 * noise )
        {
            return;
        }

        // The star: of the groups of connected pixels 3 noise levels above the background, the one with the
        // brightest pixel among those of at least 4 pixels (single hot pixels are not stars) and at most a
        // quarter of the region.
        cv::compare( grey, background.m_level + 3 * noise, a_work.m_mask, cv::CMP_GT );
        const int groups = cv::connectedComponentsWithStats( a_work.m_mask, a_work.m_labels, a_work.m_componentStats, a_work.m_centroids, 8, CV_32S );
        int star = 0;
        float starPeak = 0;
        for( int group = 1; group < groups; group++ )
        {
            const int area = a_work.m_componentStats.at< int >( group, cv::CC_STAT_AREA );
            if( area < 4 || uint64_t( area ) * 4 > samples )
            {
                continue;
            }

            const cv::Rect box = boxOf( a_work, group );
            for( int y = box.y; y < box.br().y; y++ )
            {
                const float* row = grey.ptr< float >( y );
                const int* labels = a_work.m_labels.ptr< int >( y );
                for( int x = box.x; x < box.br().x; x++ )
                {
                    if( labels[ x ] == group && row[ x ] > starPeak )
                    {
                        starPeak = row[ x ];
                        star = group;
                    }
                }
            }
        }

        if( star == 0 || starPeak - background.m_level < 8 * noise )
        {
            return;
        }

        const Star found = starOf( a_work, boxOf( a_work, star ), star, background.m_level );
        if( found.m_flux <= 0 )
        {
            return;
        }

        a_stats.m_star = true;
        a_stats.m_hfr = found.m_hfr * a_scale;
        a_stats.m_centre = cv::Point2d( a_origin.x + ( found.m_centre.x + 0.5 ) * a_scale - 0.5, a_origin.y + ( found.m_centre.y + 0.5 ) * a_scale - 0.5 );
    }

    // A Bahtinov mask's three spikes in the grey region (each pixel standing for a_scale x a_scale image pixels at
    // a_origin): the bright pixels outside the star's core are put on lines of every angle (a Hough transform),
    // the three strongest angles taken as the spikes, and each spike fitted to its own pixels.
    void measureBahtinov( const std::vector< uint32_t >& a_greyCounts, double a_scale, const cv::Point2d& a_origin,
                          RegionWork& a_work, BahtinovStats& a_stats )
    {
        const cv::Mat& grey = a_work.m_grey;
        if( grey.cols < 16 || grey.rows < 16 )
        {
            return;
        }

        const Background background = backgroundOf( a_greyCounts, grey.total() );
        const double noise = background.m_noise;
        double peak = 0;
        cv::Point peakAt;
        cv::minMaxLoc( grey, nullptr, &peak, nullptr, &peakAt );
        if( peak - background.m_level < 20 * noise )
        {
            return;
        }

        // Without a selection around the star (e.g. the whole image), only the area around the brightest pixel.
        constexpr int sm_window = 640;
        cv::Rect window( 0, 0, grey.cols, grey.rows );
        if( grey.cols > sm_window || grey.rows > sm_window )
        {
            window &= cv::Rect( peakAt.x - sm_window / 2, peakAt.y - sm_window / 2, sm_window, sm_window );
        }

        const cv::Mat area = grey( window );
        peakAt -= window.tl();
        const cv::Point2d origin( a_origin.x + window.x * a_scale, a_origin.y + window.y * a_scale );

        // The core: the pixels above half the peak connected to it. Its pixels are on every line through it, so
        // they are left out, with a margin.
        cv::compare( area, background.m_level + 0.5 * ( peak - background.m_level ), a_work.m_mask, cv::CMP_GT );
        cv::connectedComponentsWithStats( a_work.m_mask, a_work.m_labels, a_work.m_componentStats, a_work.m_centroids, 8, CV_32S );
        const int core = a_work.m_labels.at< int >( peakAt );
        const cv::Point2d centre( a_work.m_centroids.at< double >( core, 0 ), a_work.m_centroids.at< double >( core, 1 ) );
        const double coreRadius = 1.5 * std::sqrt( a_work.m_componentStats.at< int >( core, cv::CC_STAT_AREA ) / CV_PI ) + 2.0;

        // The spikes' pixels: 4 noise levels above the background, weighted by how much; the brightest if many.
        std::vector< cv::Point3f >& points = a_work.m_points;
        points.clear();
        const float threshold = static_cast< float >( background.m_level + 4 * noise );
        for( int y = 0; y < area.rows; y++ )
        {
            const float* row = area.ptr< float >( y );
            for( int x = 0; x < area.cols; x++ )
            {
                if( row[ x ] > threshold && std::hypot( x - centre.x, y - centre.y ) > coreRadius )
                {
                    points.emplace_back( static_cast< float >( x - centre.x ), static_cast< float >( y - centre.y ), row[ x ] - static_cast< float >( background.m_level ) );
                }
            }
        }

        constexpr size_t sm_maxPoints = 150000;
        if( points.size() > sm_maxPoints )
        {
            std::nth_element( points.begin(), points.begin() + sm_maxPoints, points.end(), []( const cv::Point3f& a_a, const cv::Point3f& a_b )
            { return a_a.z > a_b.z; } );
            points.resize( sm_maxPoints );
        }

        if( points.size() < 30 )
        {
            return;
        }

        // Lines at every quarter degree, at every whole pixel's distance from the core.
        constexpr int sm_angles = 720;
        float reach = 0;
        for( const cv::Point3f& point : points )
        {
            reach = std::max( reach, std::hypot( point.x, point.y ) );
        }

        const int half = static_cast< int >( std::ceil( reach ) ) + 2;
        const int distances = 2 * half + 1;
        std::vector< float >& hough = a_work.m_hough;
        hough.assign( size_t( sm_angles ) * distances, 0.0f );
        std::vector< float > strength( sm_angles, 0.0f );
        std::vector< int > strongest( sm_angles, 0 );
        cv::parallel_for_( cv::Range( 0, sm_angles ), [ & ]( const cv::Range& a_range )
        {
            for( int a = a_range.start; a < a_range.end; a++ )
            {
                const double angle = a * CV_PI / sm_angles;
                const float c = static_cast< float >( std::cos( angle ) );
                const float sn = static_cast< float >( std::sin( angle ) );
                float* line = &hough[ size_t( a ) * distances ];
                for( const cv::Point3f& point : points )
                {
                    line[ static_cast< int >( std::lround( point.x * c + point.y * sn ) ) + half ] += point.z;
                }

                for( int d = 1; d + 1 < distances; d++ )
                {
                    const float value = line[ d - 1 ] + 2 * line[ d ] + line[ d + 1 ];
                    if( value > strength[ a ] )
                    {
                        strength[ a ] = value;
                        strongest[ a ] = d;
                    }
                }
            }
        } );

        // The three strongest angles at least 4 degrees apart (angles wrap at 180), each well above the usual.
        std::vector< float > sorted = strength;
        std::nth_element( sorted.begin(), sorted.begin() + sm_angles / 2, sorted.end() );
        const float usual = sorted[ sm_angles / 2 ];
        std::vector< float > left = strength;
        std::array< int, 3 > angles{};
        for( int& found : angles )
        {
            found = static_cast< int >( std::max_element( left.begin(), left.end() ) - left.begin() );
            if( left[ found ] < 2.0f * usual || left[ found ] <= 0 )
            {
                return;
            }

            for( int d = -16; d <= 16; d++ )
            {
                left[ ( found + d + sm_angles ) % sm_angles ] = -1.0f;
            }
        }

        // Each line as its normal (unit length) and its distance from the core along it.
        std::array< cv::Point2d, 3 > normals;
        std::array< double, 3 > offsets{};
        for( int i = 0; i < 3; i++ )
        {
            const double angle = angles[ i ] * CV_PI / sm_angles;
            normals[ i ] = cv::Point2d( std::cos( angle ), std::sin( angle ) );
            offsets[ i ] = strongest[ angles[ i ] ] - half;
        }

        // Fitted to the pixels near each line and nearer it than to the others (weighted total least squares),
        // in a narrower band each time.
        for( const double band : { 3.0, 2.5, 2.0 } )
        {
            std::array< double, 3 > weight{};
            std::array< cv::Point2d, 3 > mean;
            std::array< std::array< double, 3 >, 3 > moments{};
            for( const cv::Point3f& point : points )
            {
                int nearest = -1;
                double nearestDistance = band;
                for( int i = 0; i < 3; i++ )
                {
                    const double distance = std::abs( point.x * normals[ i ].x + point.y * normals[ i ].y - offsets[ i ] );
                    if( distance < nearestDistance )
                    {
                        nearestDistance = distance;
                        nearest = i;
                    }
                }

                if( nearest >= 0 )
                {
                    weight[ nearest ] += point.z;
                    mean[ nearest ] += cv::Point2d( point.x, point.y ) * double( point.z );
                    moments[ nearest ][ 0 ] += double( point.z ) * point.x * point.x;
                    moments[ nearest ][ 1 ] += double( point.z ) * point.x * point.y;
                    moments[ nearest ][ 2 ] += double( point.z ) * point.y * point.y;
                }
            }

            for( int i = 0; i < 3; i++ )
            {
                if( weight[ i ] <= 0 )
                {
                    return;
                }

                const cv::Point2d m = mean[ i ] / weight[ i ];
                const double xx = moments[ i ][ 0 ] / weight[ i ] - m.x * m.x;
                const double xy = moments[ i ][ 1 ] / weight[ i ] - m.x * m.y;
                const double yy = moments[ i ][ 2 ] / weight[ i ] - m.y * m.y;
                // The direction of the largest spread is the line's; its normal is across it.
                const double along = 0.5 * std::atan2( 2 * xy, xx - yy );
                cv::Point2d normal( -std::sin( along ), std::cos( along ) );
                if( normal.y < 0 || ( normal.y == 0 && normal.x < 0 ) )
                {
                    normal = -normal;
                }

                normals[ i ] = normal;
                offsets[ i ] = m.dot( normal );
            }
        }

        // The middle spike lies between the other two in angle.
        const auto apart = [ & ]( int a_i, int a_j )
        {
            const double difference = std::abs( std::atan2( normals[ a_i ].y, normals[ a_i ].x ) - std::atan2( normals[ a_j ].y, normals[ a_j ].x ) );
            return std::min( difference, CV_PI - difference );
        };

        int middle = 0;
        double narrowest = 1e9;
        for( int i = 0; i < 3; i++ )
        {
            const double widest = std::max( apart( i, ( i + 1 ) % 3 ), apart( i, ( i + 2 ) % 3 ) );
            if( widest < narrowest )
            {
                narrowest = widest;
                middle = i;
            }
        }

        const int first = ( middle + 1 ) % 3;
        const int second = ( middle + 2 ) % 3;
        const double determinant = normals[ first ].x * normals[ second ].y - normals[ first ].y * normals[ second ].x;
        if( std::abs( determinant ) < 1e-3 )
        {
            return;
        }

        const cv::Point2d crossing( ( offsets[ first ] * normals[ second ].y - offsets[ second ] * normals[ first ].y ) / determinant,
                                    ( normals[ first ].x * offsets[ second ] - normals[ second ].x * offsets[ first ] ) / determinant );
        // From the grey image's pixels (relative to the core) to the image's.
        const auto toImage = [ & ]( const cv::Point2d& a_point )
        {
            return cv::Point2d( origin.x + ( a_point.x + centre.x + 0.5 ) * a_scale - 0.5, origin.y + ( a_point.y + centre.y + 0.5 ) * a_scale - 0.5 );
        };

        for( int i = 0; i < 3; i++ )
        {
            a_stats.m_points[ i ] = toImage( normals[ i ] * offsets[ i ] );
            a_stats.m_directions[ i ] = cv::Point2d( -normals[ i ].y, normals[ i ].x );
        }

        a_stats.m_middle = middle;
        a_stats.m_crossing = toImage( crossing );
        a_stats.m_offset = ( offsets[ middle ] - crossing.dot( normals[ middle ] ) ) * a_scale;
        a_stats.m_found = true;
    }

    // Measures a_rect of a_raw from all its pixels: statistics per colour, its peak, and the focus values. T is
    // uint8_t or uint16_t.
    template< typename T >
    void measureRegion( const cv::Mat& a_raw, uint32_t a_fourcc, cv::Rect a_rect, uint32_t a_saturation, RegionWork& a_work,
                        RegionStats& a_stats, bool a_bahtinov = false )
    {
        constexpr size_t sm_levels = size_t( 1 ) << ( 8 * sizeof( T ) );
        const int channels = a_raw.channels();
        const int used = std::min( channels, 3 );
        const bool bayer = channels == 1 && !isMono( a_fourcc );
        const int histograms = channels == 1 && !bayer ? 1 : 3;
        const std::array< int, 4 > target = histogramOf( a_fourcc, channels );
        // Bayer: whole 2x2 blocks, so each colour has its share.
        if( bayer )
        {
            a_rect = cv::Rect( a_rect.x & ~1, a_rect.y & ~1, a_rect.width & ~1, a_rect.height & ~1 );
        }

        a_rect &= cv::Rect( 0, 0, a_raw.cols, a_raw.rows );
        if( a_rect.width < 2 || a_rect.height < 2 )
        {
            return;
        }

        // Blocks of 2x2 (Bayer) or single pixels; each block is one pixel of the grey image for the focus values.
        const int unit = bayer ? 2 : 1;
        cv::Mat& grey = a_work.m_grey;
        grey.create( a_rect.height / unit, a_rect.width / unit, CV_32F );
        const size_t greyLevels = ( sm_levels - 1 ) * unit * unit * used + 1;
        // Bands of rows in parallel, each counting into its own histograms.
        const int bands = std::clamp( grey.rows / 64, 1, 16 );
        a_work.m_counts.resize( bands );
        a_work.m_greyCounts.resize( bands );
        a_work.m_bits.assign( bands, 0 );
        cv::parallel_for_( cv::Range( 0, bands ), [ & ]( const cv::Range& a_range )
        {
            for( int band = a_range.start; band < a_range.end; band++ )
            {
                std::vector< uint32_t >& counts = a_work.m_counts[ band ];
                std::vector< uint32_t >& greyCounts = a_work.m_greyCounts[ band ];
                counts.assign( sm_levels * histograms, 0 );
                greyCounts.assign( greyLevels, 0 );
                uint32_t bits = 0;
                for( int gy = band * grey.rows / bands; gy < ( band + 1 ) * grey.rows / bands; gy++ )
                {
                    float* greyRow = grey.ptr< float >( gy );
                    for( int gx = 0; gx < grey.cols; gx++ )
                    {
                        uint32_t sum = 0;
                        for( int dy = 0; dy < unit; dy++ )
                        {
                            const T* pixel = a_raw.ptr< T >( a_rect.y + gy * unit + dy ) + ( a_rect.x + gx * unit ) * channels;
                            for( int dx = 0; dx < unit; dx++, pixel += channels )
                            {
                                for( int c = 0; c < used; c++ )
                                {
                                    const uint32_t value = pixel[ c ];
                                    counts[ ( channels == 1 ? target[ dy * 2 + dx ] : target[ c ] ) * sm_levels + value ]++;
                                    bits |= value;
                                    sum += value;
                                }
                            }
                        }

                        greyRow[ gx ] = static_cast< float >( sum );
                        greyCounts[ sum ]++;
                    }
                }

                a_work.m_bits[ band ] = bits;
            }
        } );

        // The bands added into the first.
        std::vector< uint32_t >& counts = a_work.m_counts[ 0 ];
        std::vector< uint32_t >& greyCounts = a_work.m_greyCounts[ 0 ];
        uint32_t bits = a_work.m_bits[ 0 ];
        for( int band = 1; band < bands; band++ )
        {
            for( size_t i = 0; i < counts.size(); i++ )
            {
                counts[ i ] += a_work.m_counts[ band ][ i ];
            }

            for( size_t i = 0; i < greyCounts.size(); i++ )
            {
                greyCounts[ i ] += a_work.m_greyCounts[ band ][ i ];
            }

            bits |= a_work.m_bits[ band ];
        }

        a_stats.m_channels.assign( histograms, {} );
        a_stats.m_peak = 0;
        for( int h = 0; h < histograms; h++ )
        {
            const uint32_t* channelCounts = &counts[ h * sm_levels ];
            uint64_t samples = 0;
            double sum = 0;
            double squares = 0;
            ChannelStats& stats = a_stats.m_channels[ h ];
            bool first = true;
            for( size_t value = 0; value < sm_levels; value++ )
            {
                if( channelCounts[ value ] == 0 )
                {
                    continue;
                }

                if( first )
                {
                    stats.m_min = static_cast< uint32_t >( value );
                    first = false;
                }

                stats.m_max = static_cast< uint32_t >( value );
                samples += channelCounts[ value ];
                sum += double( value ) * channelCounts[ value ];
                squares += double( value ) * value * channelCounts[ value ];
            }

            if( samples == 0 )
            {
                continue;
            }

            stats.m_mean = sum / samples;
            stats.m_stdDev = std::sqrt( std::max( 0.0, squares / samples - stats.m_mean * stats.m_mean ) );
            uint64_t below = 0;
            for( size_t value = 0; value < sm_levels; value++ )
            {
                below += channelCounts[ value ];
                if( below * 2 >= samples )
                {
                    stats.m_median = double( value );
                    break;
                }
            }

            a_stats.m_peak = std::max( a_stats.m_peak, stats.m_max );
        }

        const uint32_t lowest = bits & ( ~bits + 1 );
        const uint32_t automatic = sizeof( T ) == 1 || bits == 0 ? uint32_t( sm_levels - 1 ) : uint32_t( 0xffff & ~( lowest - 1 ) );
        const uint32_t clip = a_saturation > 0 ? std::min( a_saturation, uint32_t( sm_levels - 1 ) ) : automatic;
        a_stats.m_saturated = a_stats.m_peak >= clip;
        a_stats.m_clip = clip;
        a_stats.m_rect = a_rect;
        measureFocus( greyCounts, unit, cv::Point2d( a_rect.x, a_rect.y ), a_work, a_stats );
        if( a_bahtinov )
        {
            measureBahtinov( greyCounts, unit, cv::Point2d( a_rect.x, a_rect.y ), a_work, a_stats.m_bahtinov );
        }

        a_stats.m_valid = true;
    }

    // The stars across all of a_raw, and their sharpness per tile (see FieldStats).
    void measureField( const cv::Mat& a_raw, uint32_t a_fourcc, uint32_t a_saturation, RegionWork& a_work, FieldStats& a_field )
    {
        const auto started = Clock::now();
        a_field = FieldStats();
        a_field.m_size = a_raw.size();
        RegionStats whole;
        const cv::Rect all( 0, 0, a_raw.cols, a_raw.rows );
        if( a_raw.depth() == CV_16U )
        {
            measureRegion< uint16_t >( a_raw, a_fourcc, all, a_saturation, a_work, whole );
        }
        else
        {
            measureRegion< uint8_t >( a_raw, a_fourcc, all, a_saturation, a_work, whole );
        }

        if( !whole.m_valid )
        {
            return;
        }

        const cv::Mat& grey = a_work.m_grey;
        const int unit = a_raw.cols / std::max( 1, grey.cols );
        const Background background = backgroundOf( a_work.m_greyCounts[ 0 ], grey.total() );
        const double noise = background.m_noise;
        // Stars as in the focus values: groups of at least 4 connected pixels 3 noise levels above the background
        // with a peak 8 above it; not touching the edge, not too large, not saturated.
        cv::compare( grey, background.m_level + 3 * noise, a_work.m_mask, cv::CMP_GT );
        const int groups = cv::connectedComponentsWithStats( a_work.m_mask, a_work.m_labels, a_work.m_componentStats, a_work.m_centroids, 8, CV_32S );
        struct Found
        {
            FieldStar m_star;
            double m_flux;
        };

        std::vector< Found > stars;
        const int largest = std::max( 16, static_cast< int >( grey.total() / 2000 ) );
        for( int group = 1; group < groups; group++ )
        {
            const int area = a_work.m_componentStats.at< int >( group, cv::CC_STAT_AREA );
            if( area < 4 || area > largest )
            {
                continue;
            }

            const cv::Rect box = boxOf( a_work, group );
            if( box.x == 0 || box.y == 0 || box.br().x >= grey.cols || box.br().y >= grey.rows )
            {
                continue;
            }

            double peak = 0;
            cv::minMaxLoc( grey( box ), nullptr, &peak );
            if( peak - background.m_level < 8 * noise )
            {
                continue;
            }

            // (Not for 4 channel images, whose fourth is not a colour.)
            double rawPeak = 0;
            if( a_raw.channels() <= 3 )
            {
                cv::minMaxLoc( a_raw( cv::Rect( box.x * unit, box.y * unit, box.width * unit, box.height * unit ) ).reshape( 1 ), nullptr, &rawPeak );
            }

            if( rawPeak >= whole.m_clip )
            {
                continue;
            }

            const Star star = starOf( a_work, box, group, background.m_level );
            if( star.m_flux <= 0 )
            {
                continue;
            }

            Found found;
            found.m_star.m_centre = cv::Point2f( static_cast< float >( ( star.m_centre.x + 0.5 ) * unit - 0.5 ), static_cast< float >( ( star.m_centre.y + 0.5 ) * unit - 0.5 ) );
            found.m_star.m_hfr = static_cast< float >( star.m_hfr * unit );
            found.m_flux = star.m_flux;
            stars.push_back( found );
        }

        constexpr int sm_tiles = FieldStats::sm_tiles;
        std::array< std::vector< float >, sm_tiles * sm_tiles > tiles;
        for( const Found& found : stars )
        {
            const int column = std::min( sm_tiles - 1, static_cast< int >( found.m_star.m_centre.x * sm_tiles / a_raw.cols ) );
            const int row = std::min( sm_tiles - 1, static_cast< int >( found.m_star.m_centre.y * sm_tiles / a_raw.rows ) );
            tiles[ row * sm_tiles + column ].push_back( found.m_star.m_hfr );
        }

        for( int t = 0; t < sm_tiles * sm_tiles; t++ )
        {
            std::vector< float >& values = tiles[ t ];
            a_field.m_stars[ t ] = static_cast< int >( values.size() );
            if( values.size() >= 3 )
            {
                std::nth_element( values.begin(), values.begin() + values.size() / 2, values.end() );
                a_field.m_hfr[ t ] = values[ values.size() / 2 ];
            }
        }

        a_field.m_total = static_cast< int >( stars.size() );
        const double centre = a_field.m_hfr[ 4 ];
        const std::array< double, 4 > corners = { a_field.m_hfr[ 0 ], a_field.m_hfr[ 2 ], a_field.m_hfr[ 6 ], a_field.m_hfr[ 8 ] };
        if( centre > 0 && *std::min_element( corners.begin(), corners.end() ) > 0 )
        {
            const double mean = ( corners[ 0 ] + corners[ 1 ] + corners[ 2 ] + corners[ 3 ] ) / 4;
            a_field.m_corners = true;
            a_field.m_tilt = ( *std::max_element( corners.begin(), corners.end() ) - *std::min_element( corners.begin(), corners.end() ) ) / mean * 100;
            a_field.m_curvature = ( mean - centre ) / centre * 100;
        }

        // The brightest, to show them.
        constexpr size_t sm_shown = 500;
        if( stars.size() > sm_shown )
        {
            std::nth_element( stars.begin(), stars.begin() + sm_shown, stars.end(), []( const Found& a_a, const Found& a_b )
            { return a_a.m_flux > a_b.m_flux; } );
            stars.resize( sm_shown );
        }

        for( const Found& found : stars )
        {
            a_field.m_shown.push_back( found.m_star );
        }

        a_field.m_valid = true;
        a_field.m_ms = std::chrono::duration< double, std::milli >( Clock::now() - started ).count();
    }

    // The stream's file: it gets a new inode when its writer creates the stream anew. 0 if it does not exist.
    ino_t inodeOf( const std::string& a_name )
    {
        struct stat desc;
        return stat( ( "/dev/shm/" + a_name ).c_str(), &desc ) == 0 ? desc.st_ino : 0;
    }
}

FrameSource::FrameSource( const std::string& a_name )
    : m_name( a_name )
{
    m_thread = std::thread( [ this ]
    { run(); } );
    m_fieldThread = std::thread( [ this ]
    { runField(); } );
}

FrameSource::~FrameSource()
{
    m_stop = true;
    m_thread.join();
    {
        std::lock_guard< std::mutex > lock( m_fieldMutex );
        m_fieldWake.notify_all();
    }

    m_fieldThread.join();
}

void FrameSource::runField()
{
    std::unique_lock< std::mutex > lock( m_fieldMutex );
    while( true )
    {
        m_fieldWake.wait( lock, [ this ]
        { return m_stop || m_fieldPending; } );
        if( m_stop )
        {
            return;
        }

        cv::Mat raw;
        std::swap( raw, m_fieldRaw );
        const uint32_t fourcc = m_fieldFourcc;
        const uint32_t saturation = m_fieldSaturation;
        const int image = m_fieldRawImage;
        m_fieldPending = false;
        m_fieldBusy = true;
        lock.unlock();
        FieldStats field;
        measureField( raw, fourcc, saturation, m_fieldWork, field );
        lock.lock();
        m_fieldBusy = false;
        m_fieldResult = std::move( field );
        m_fieldResultImage = image;
        // Its buffer for the next image.
        if( m_fieldRaw.empty() )
        {
            m_fieldRaw = std::move( raw );
        }
    }
}

// Gives image a_index to the field measurement about once a second, and a_image its last result.
void FrameSource::updateField( int a_index, ViewImage& a_image )
{
    std::lock_guard< std::mutex > lock( m_fieldMutex );
    if( !m_field )
    {
        m_fieldResultImage = -1;
        a_image.m_field = FieldStats();
        return;
    }

    if( a_index == m_fieldImage )
    {
        const auto now = Clock::now();
        if( !m_fieldPending && !m_fieldBusy && now - m_fieldLast >= std::chrono::seconds( 1 ) )
        {
            a_image.m_raw.copyTo( m_fieldRaw );
            m_fieldFourcc = a_image.m_fourcc;
            m_fieldSaturation = a_image.m_saturation;
            m_fieldRawImage = a_index;
            m_fieldPending = true;
            m_fieldLast = now;
            m_fieldWake.notify_all();
        }
    }

    // Only for the image measured, and while its size is the same.
    if( m_fieldResultImage == a_index && m_fieldResult.m_size == a_image.m_raw.size() )
    {
        a_image.m_field = m_fieldResult;
    }
    else
    {
        a_image.m_field = FieldStats();
    }
}

void FrameSource::setName( const std::string& a_name )
{
    std::lock_guard< std::mutex > lock( m_mutex );
    if( a_name != m_name )
    {
        m_name = a_name;
        m_nameChanged = true;
    }
}

void FrameSource::setSelection( int a_image, const cv::Rect& a_rect )
{
    std::lock_guard< std::mutex > lock( m_mutex );
    m_selectionImage = a_image;
    m_selectionRect = a_rect;
}

std::string FrameSource::name() const
{
    std::lock_guard< std::mutex > lock( m_mutex );
    return m_name;
}

bool FrameSource::take( ViewFrame& a_frame )
{
    std::lock_guard< std::mutex > lock( m_mutex );
    if( m_ready.m_serial <= a_frame.m_serial )
    {
        return false;
    }

    // Swapped, not copied: the frame given back is converted into again later.
    std::swap( a_frame, m_ready );
    return true;
}

FrameSource::State FrameSource::state() const
{
    return m_state;
}

double FrameSource::inputFps() const
{
    return m_inputFps;
}

uint64_t FrameSource::skippedFrames() const
{
    return m_skipped;
}

std::string FrameSource::problem() const
{
    std::lock_guard< std::mutex > lock( m_mutex );
    return m_problem;
}

void FrameSource::setProblem( const std::string& a_problem )
{
    std::lock_guard< std::mutex > lock( m_mutex );
    m_problem = a_problem;
}

void FrameSource::run()
{
    std::unique_ptr< sepia::Reader > reader;
    std::string name;
    ino_t inode = 0;
    uint64_t last = 0;
    uint64_t serial = 0;
    ViewFrame work;
    Clock::time_point lastFrame = Clock::now();
    Clock::time_point fpsStart = Clock::now();
    int fpsFrames = 0;

    while( !m_stop )
    {
        {
            std::lock_guard< std::mutex > lock( m_mutex );
            if( m_nameChanged || name.empty() )
            {
                name = m_name;
                m_nameChanged = false;
                reader.reset();
            }
        }

        if( !reader )
        {
            m_state = State::WaitingForStream;
            m_inputFps = 0;
            const ino_t current = inodeOf( name );
            auto opened = current ? std::make_unique< sepia::Reader >( name, 0 ) : nullptr;
            if( !opened || !opened->isOpen() )
            {
                std::this_thread::sleep_for( std::chrono::milliseconds( 200 ) );
                continue;
            }

            reader = std::move( opened );
            inode = current;
            last = 0;
            lastFrame = Clock::now();
            m_state = State::WaitingForFrames;
        }

        // Only frames newer than the last one: when the writer pauses, this waits instead of repeating it.
        if( !reader->latest( 100, last ) )
        {
            const auto idle = Clock::now() - lastFrame;
            if( idle > std::chrono::seconds( 1 ) )
            {
                m_state = State::WaitingForFrames;
                m_inputFps = 0;
                // Removed, or created anew by a restarted writer: open it again.
                if( inodeOf( name ) != inode )
                {
                    reader.reset();
                }
            }

            continue;
        }

        const uint64_t sequence = reader->getSequence();
        if( last != 0 && sequence > last + 1 )
        {
            m_skipped += sequence - last - 1;
        }

        last = sequence;
        lastFrame = Clock::now();
        m_state = State::Streaming;
        fpsFrames++;
        const double fpsSeconds = std::chrono::duration< double >( lastFrame - fpsStart ).count();
        if( fpsSeconds >= 1.0 )
        {
            m_inputFps = fpsFrames / fpsSeconds;
            fpsFrames = 0;
            fpsStart = lastFrame;
        }

        const auto start = Clock::now();
        const bool converted = convert( *reader, work );
        // The frame is copied: give the element back to the writer at once.
        reader->release();
        if( !converted )
        {
            continue;
        }

        work.m_convertMs = std::chrono::duration< double, std::milli >( Clock::now() - start ).count();
        work.m_sequence = sequence;
        work.m_serial = ++serial;
        std::lock_guard< std::mutex > lock( m_mutex );
        std::swap( work, m_ready );
    }
}

bool FrameSource::convert( sepia::Reader& a_reader, ViewFrame& a_frame )
{
    int selectionImage = -1;
    cv::Rect selection;
    {
        std::lock_guard< std::mutex > lock( m_mutex );
        selectionImage = m_selectionImage;
        selection = m_selectionRect;
    }

    const unsigned int count = a_reader.getGroupHeader()->count;
    a_frame.m_images.resize( count );
    // A dark frame asked for starts with this frame.
    const int wanted = m_darkRequest.exchange( 0 );
    if( wanted > 0 )
    {
        m_darkTarget = wanted;
        m_darkTaken = 0;
        m_darkSums.assign( count, cv::Mat() );
        m_darkBits.assign( count, 0 );
        m_darkFourccs.assign( count, 0 );
        m_darkOffsets.assign( count, cv::Point() );
        m_darkBinnings.assign( count, 0 );
        m_darkWhiteLevels.assign( count, 0 );
        m_darkAdded.assign( count, 0 );
        m_darkProgress = 0;
        m_darkWanted = wanted;
    }

    m_mismatchNow = false;
    for( unsigned int i = 0; i < count; i++ )
    {
        const sepia::Stream::image_header_t* header = a_reader.getHeader( i );
        const void* data = a_reader.getAddress( i );
        if( !header || !data || header->size < uint64_t( header->width ) * header->height * header->bpp / 8 )
        {
            setProblem( "image " + std::to_string( i ) + ": header does not match its data" );
            return false;
        }

        ViewImage& image = a_frame.m_images[ i ];
        // Before prepareImage(): which part of a dark frame is subtracted depends on it.
        image.m_offsetX = header->offset_x;
        image.m_offsetY = header->offset_y;
        image.m_binning = header->binning;
        image.m_whiteLevel = header->bit_depth > 0 && header->bit_depth + header->bit_shift <= 16
                                 ? ( ( 1u << header->bit_depth ) - 1 ) << header->bit_shift
                                 : 0u;
        if( !prepareImage( data, header->width, header->height, header->bpp, header->fourcc, static_cast< int >( i ), image ) )
        {
            return false;
        }

        image.m_frameNumber = header->frame_number;
        image.m_tvSec = header->tv_sec;
        image.m_tvUsec = header->tv_usec;
        // The field is measured from the frames, also while the stack is shown.
        updateField( static_cast< int >( i ), image );
        image.m_stacked = 0;
        image.m_drizzle = 1;
        if( m_stacking && int( i ) == m_stackImage )
        {
            // Frames with and without the dark frame do not belong in one stack.
            if( image.m_darkSubtracted != m_stackDarkSubtracted || image.m_whiteLevel != m_stackWhiteLevel )
            {
                m_stackDarkSubtracted = image.m_darkSubtracted;
                m_stackWhiteLevel = image.m_whiteLevel;
                m_stacker.reset();
            }

            // The time it was taken, for the prediction of the scene's motion (0 if the stream has none).
            m_stacker.add( image.m_raw, image.m_fourcc, image.m_tvSec + image.m_tvUsec * 1e-6 );
            if( m_stacker.status().m_stacked == 0 )
            {
                m_stackShown.release();
            }

            m_stacker.result( m_stackShown, m_stackShownFourcc, m_stackSerial, m_stackShownFrames, m_stackShownScale );
            if( m_showStack && !m_stackShown.empty() )
            {
                // The stacker scales 8-bit frames to 16-bit levels (x 256): so is their white level.
                const bool eightBit = image.m_raw.depth() == CV_8U;
                m_stackShown.copyTo( image.m_raw );
                image.m_original.release();
                image.m_fourcc = m_stackShownFourcc;
                image.m_bpp = 16;
                image.m_whiteLevel = eightBit && image.m_whiteLevel > 0 ? image.m_whiteLevel * 256 : image.m_whiteLevel;
                image.m_saturation = m_saturationLevel > 0 ? m_saturationLevel.load() : image.m_whiteLevel;
                image.m_stacked = m_stackShownFrames;
                image.m_drizzle = m_stackShownScale;
            }
        }

        renderImage( image );
        image.m_region = RegionStats();
        if( int( i ) == selectionImage && selection.width > 0 && selection.height > 0 )
        {
            if( image.m_raw.depth() == CV_16U )
            {
                measureRegion< uint16_t >( image.m_raw, image.m_fourcc, selection, image.m_saturation, m_regionWork, image.m_region, m_bahtinov );
            }
            else
            {
                measureRegion< uint8_t >( image.m_raw, image.m_fourcc, selection, image.m_saturation, m_regionWork, image.m_region, m_bahtinov );
            }
        }
    }

    m_darkMismatch = m_mismatchNow;
    finishDark( a_frame );
    setProblem( "" );
    return true;
}

// Counts the frame into the dark frame being taken; with its frames all in, makes the dark frame of each image.
void FrameSource::finishDark( const ViewFrame& a_frame )
{
    if( m_darkTarget > 0 )
    {
        m_darkProgress = ++m_darkTaken;
        if( m_darkTaken >= m_darkTarget )
        {
            std::vector< Dark > darks( m_darkSums.size() );
            for( size_t i = 0; i < m_darkSums.size(); i++ )
            {
                if( m_darkSums[ i ].empty() || m_darkAdded[ i ] == 0 )
                {
                    continue;
                }

                const cv::Mat& raw = a_frame.m_images[ i ].m_original.empty() ? a_frame.m_images[ i ].m_raw : a_frame.m_images[ i ].m_original;
                const int depth = m_darkBits[ i ] > 255 || ( !raw.empty() && raw.depth() == CV_16U ) ? CV_16U : CV_8U;
                m_darkSums[ i ].convertTo( darks[ i ].m_mean, CV_MAKETYPE( depth, m_darkSums[ i ].channels() ), 1.0 / m_darkAdded[ i ] );
                darks[ i ].m_fourcc = m_darkFourccs[ i ];
                const uint32_t bits = m_darkBits[ i ];
                const uint32_t lowest = bits & ( ~bits + 1 );
                darks[ i ].m_clip = depth == CV_8U ? 255u : bits == 0 ? 65535u
                                                                      : uint32_t( 0xffff & ~( lowest - 1 ) );
                darks[ i ].m_frames = m_darkAdded[ i ];
                darks[ i ].m_offset = m_darkOffsets[ i ];
                darks[ i ].m_binning = m_darkBinnings[ i ];
                darks[ i ].m_whiteLevel = m_darkWhiteLevels[ i ];
                if( m_darkWhiteLevels[ i ] > 0 )
                {
                    darks[ i ].m_clip = m_darkWhiteLevels[ i ];
                }
            }

            {
                std::lock_guard< std::mutex > lock( m_darkMutex );
                m_darks = std::move( darks );
            }

            // A stack of frames less the old dark frame does not go on with the new one.
            if( m_stacking && m_subtractDark )
            {
                m_stacker.reset();
            }

            m_darkSums.clear();
            m_darkTarget = 0;
            m_darkWanted = 0;
        }
    }
}

void FrameSource::clearDark()
{
    std::lock_guard< std::mutex > lock( m_darkMutex );
    m_darks.clear();
}

FrameSource::DarkStatus FrameSource::darkStatus() const
{
    DarkStatus status;
    status.m_wanted = m_darkWanted;
    status.m_progress = m_darkProgress;
    status.m_mismatch = m_darkMismatch;
    std::lock_guard< std::mutex > lock( m_darkMutex );
    if( !m_darks.empty() && !m_darks[ 0 ].m_mean.empty() )
    {
        status.m_frames = m_darks[ 0 ].m_frames;
        status.m_size = m_darks[ 0 ].m_mean.size();
        status.m_offset = m_darks[ 0 ].m_offset;
        status.m_binning = m_darks[ 0 ].m_binning;
    }

    return status;
}

cv::Rect FrameSource::darkPart( const Dark& a_dark, const ViewImage& a_image, const cv::Mat& a_raw )
{
    if( a_dark.m_mean.type() != a_raw.type() || a_dark.m_fourcc != a_image.m_fourcc || a_raw.channels() == 4 || a_dark.m_binning != a_image.m_binning ||
        a_dark.m_whiteLevel != a_image.m_whiteLevel )
    {
        return {};
    }

    // Without a region from the stream (binning 0) an image cannot be placed in the dark frame: only the same size.
    if( a_dark.m_binning == 0 && a_dark.m_mean.size() != a_raw.size() )
    {
        return {};
    }

    // The image's place in the dark frame, both in pixels at the same binning.
    const cv::Rect part( int( a_image.m_offsetX ) - a_dark.m_offset.x, int( a_image.m_offsetY ) - a_dark.m_offset.y, a_raw.cols, a_raw.rows );
    if( part.x < 0 || part.y < 0 || part.x + part.width > a_dark.m_mean.cols || part.y + part.height > a_dark.m_mean.rows )
    {
        return {};
    }

    // Raw colour images: only from an even place does the dark frame's colour pattern line up with the image's.
    if( a_raw.channels() == 1 && !isMono( a_image.m_fourcc ) && ( part.x % 2 != 0 || part.y % 2 != 0 ) )
    {
        return {};
    }

    return part;
}

bool FrameSource::darkFrame( int a_image, cv::Mat& a_dark, uint32_t& a_fourcc, cv::Point* a_offset, uint32_t* a_binning ) const
{
    std::lock_guard< std::mutex > lock( m_darkMutex );
    if( a_image < 0 || a_image >= int( m_darks.size() ) || m_darks[ a_image ].m_mean.empty() )
    {
        return false;
    }

    m_darks[ a_image ].m_mean.copyTo( a_dark );
    a_fourcc = m_darks[ a_image ].m_fourcc;
    if( a_offset )
    {
        *a_offset = m_darks[ a_image ].m_offset;
    }

    if( a_binning )
    {
        *a_binning = m_darks[ a_image ].m_binning;
    }

    return true;
}

bool FrameSource::convertImage( const void* a_data, uint32_t a_width, uint32_t a_height, uint32_t a_bpp, uint32_t a_fourcc,
                                ViewImage& a_image )
{
    if( !prepareImage( a_data, a_width, a_height, a_bpp, a_fourcc, 0, a_image ) )
    {
        return false;
    }

    renderImage( a_image );
    return true;
}

bool FrameSource::prepareImage( const void* a_data, uint32_t a_width, uint32_t a_height, uint32_t a_bpp, uint32_t a_fourcc, int a_index,
                                ViewImage& a_image )
{
    const int width = static_cast< int >( a_width );
    const int height = static_cast< int >( a_height );
    void* data = const_cast< void* >( a_data );
    if( width <= 0 || height <= 0 )
    {
        setProblem( "empty image" );
        return false;
    }

    cv::Mat raw;
    switch( a_bpp )
    {
        case 8:
            raw = cv::Mat( height, width, CV_8UC1, data );
            break;
        case 16:
            raw = cv::Mat( height, width, CV_16UC1, data );
            break;
        case 24:
            raw = cv::Mat( height, width, CV_8UC3, data );
            break;
        case 32:
            raw = cv::Mat( height, width, CV_8UC4, data );
            break;
        default:
            setProblem( std::to_string( a_bpp ) + " bits per pixel is not supported" );
            return false;
    }

    a_image.m_fourcc = a_fourcc;
    a_image.m_bpp = a_bpp;
    // Into the dark frame being taken, with the bits its values use (for its saturation level).
    if( m_darkTarget > 0 && a_index < int( m_darkSums.size() ) )
    {
        cv::Mat& sum = m_darkSums[ a_index ];
        if( sum.empty() )
        {
            // Whole numbers, summed exactly: 32 bits hold 32767 frames of 16-bit values.
            sum = cv::Mat::zeros( raw.size(), CV_MAKETYPE( CV_32S, raw.channels() ) );
            m_darkFourccs[ a_index ] = a_fourcc;
            m_darkOffsets[ a_index ] = cv::Point( int( a_image.m_offsetX ), int( a_image.m_offsetY ) );
            m_darkBinnings[ a_index ] = a_image.m_binning;
            m_darkWhiteLevels[ a_index ] = a_image.m_whiteLevel;
        }

        const bool sameRegion = m_darkOffsets[ a_index ] == cv::Point( int( a_image.m_offsetX ), int( a_image.m_offsetY ) ) &&
                                m_darkBinnings[ a_index ] == a_image.m_binning && m_darkWhiteLevels[ a_index ] == a_image.m_whiteLevel;
        if( sum.size() == raw.size() && sum.channels() == raw.channels() && sameRegion )
        {
            cv::add( sum, raw, sum, cv::noArray(), CV_32S );
            m_darkAdded[ a_index ]++;
            if( raw.depth() == CV_16U )
            {
                const uint16_t* values = raw.ptr< uint16_t >();
                const size_t total = raw.total() * raw.channels();
                uint32_t bits = 0;
                for( size_t i = 0; i < total; i += 7 )
                {
                    bits |= values[ i ];
                }

                m_darkBits[ a_index ] |= bits;
            }
        }
    }

    // Kept for the pixel values and measurements: the stream's element is given back after this. Less the dark
    // frame while subtracting; saturated pixels stay at the saturation level, so they are still seen as such.
    a_image.m_saturation = m_saturationLevel > 0 ? m_saturationLevel.load() : a_image.m_whiteLevel;
    a_image.m_darkSubtracted = false;
    bool subtracted = false;
    if( m_subtractDark )
    {
        std::lock_guard< std::mutex > lock( m_darkMutex );
        const Dark* dark = a_index < int( m_darks.size() ) && !m_darks[ a_index ].m_mean.empty() ? &m_darks[ a_index ] : nullptr;
        cv::Rect part;
        if( dark )
        {
            part = darkPart( *dark, a_image, raw );
            if( part.empty() )
            {
                m_mismatchNow = true;
                dark = nullptr;
            }
        }

        if( dark )
        {
            raw.copyTo( a_image.m_original );
            cv::subtract( raw, dark->m_mean( part ), a_image.m_raw );
            const uint32_t clip = m_saturationLevel > 0 ? m_saturationLevel.load() : dark->m_clip;
            cv::compare( raw, double( clip ), m_high, cv::CMP_GE );
            a_image.m_raw.setTo( cv::Scalar::all( clip ), m_high );
            a_image.m_saturation = clip;
            a_image.m_darkSubtracted = true;
            subtracted = true;
        }
    }

    if( !subtracted )
    {
        raw.copyTo( a_image.m_raw );
        a_image.m_original.release();
    }

    return true;
}

void FrameSource::renderImage( ViewImage& a_image )
{
    const cv::Mat& raw = a_image.m_raw;
    const bool sixteen = raw.depth() == CV_16U;
    const uint32_t fourcc = a_image.m_fourcc;
    // The 8-bit image to show; 16-bit images are scaled (ZWO's RAW16 uses the high bits), or stretched before
    // scaling so their precision is kept.
    const bool stretch = m_stretch;
    const float midtone = std::clamp( m_midtone.load(), 0.001f, 0.999f );
    // The manual levels, kept within the input's range with white above black, or else a_automatic.
    const auto manualOr = [ this ]( std::pair< uint32_t, uint32_t > a_automatic, uint32_t a_top )
    {
        if( !m_manualStretch )
        {
            return a_automatic;
        }

        const uint32_t black = std::min( m_manualBlack.load(), a_top - 1 );
        return std::pair< uint32_t, uint32_t >( black, std::clamp( m_manualWhite.load(), black + 1, a_top ) );
    };

    a_image.m_black = 0;
    a_image.m_white = 0;
    const bool highlight = m_highlightClipped;
    a_image.m_levels.m_valid = false;
    if( m_analyse || highlight )
    {
        if( sixteen )
        {
            analyse< uint16_t >( raw, fourcc, a_image.m_saturation, m_counts, a_image.m_levels );
        }
        else
        {
            analyse< uint8_t >( raw, fourcc, a_image.m_saturation, m_counts, a_image.m_levels );
        }
    }

    cv::Mat source = raw;
    if( sixteen )
    {
        double scale = 1.0 / 256;
        double offset = 0;
        bool curved = false;
        if( stretch )
        {
            const auto [ black, white ] = manualOr( stretchLevels< uint16_t >( raw ), 65535 );
            a_image.m_black = black;
            a_image.m_white = white;
            scale = 255.0 / ( white - black );
            offset = -( black * scale );
            curved = midtone != 0.5f;
            if( curved && ( black != m_curveBlack || white != m_curveWhite || midtone != m_curveMidtone ) )
            {
                m_curve.resize( 65536 );
                for( uint32_t i = 0; i < 65536; i++ )
                {
                    const float level = ( float( i ) - float( black ) ) / float( white - black );
                    m_curve[ i ] = static_cast< uint8_t >( midtoneTransfer( midtone, level ) * 255.0f + 0.5f );
                }

                m_curveBlack = black;
                m_curveWhite = white;
                m_curveMidtone = midtone;
            }
        }

        if( curved )
        {
            // Through the table, in bands of rows in parallel (cv::LUT takes 8-bit input only).
            m_scaled.create( raw.size(), CV_MAKETYPE( CV_8U, raw.channels() ) );
            const uint8_t* curve = m_curve.data();
            cv::parallel_for_( cv::Range( 0, raw.rows ),
                               [ & ]( const cv::Range& a_rows )
            {
                const int count = raw.cols * raw.channels();
                for( int y = a_rows.start; y < a_rows.end; y++ )
                {
                    const uint16_t* in = raw.ptr< uint16_t >( y );
                    uint8_t* out = m_scaled.ptr< uint8_t >( y );
                    for( int x = 0; x < count; x++ )
                    {
                        out[ x ] = curve[ in[ x ] ];
                    }
                }
            } );
        }
        else
        {
            raw.convertTo( m_scaled, CV_8U, scale, offset );
        }

        source = m_scaled;
    }

    if( stretch && !sixteen )
    {
        const auto [ black, white ] = manualOr( stretchLevels< uint8_t >( source ), 255 );
        a_image.m_black = black;
        a_image.m_white = white;
        cv::Mat table( 1, 256, CV_8U );
        for( int i = 0; i < 256; i++ )
        {
            const double level = ( i - double( black ) ) / ( white - black );
            table.at< uint8_t >( i ) = midtone == 0.5f ? cv::saturate_cast< uint8_t >( level * 255.0 )
                                                       : static_cast< uint8_t >( midtoneTransfer( midtone, float( level ) ) * 255.0f + 0.5f );
        }

        cv::LUT( source, table, m_stretched );
        source = m_stretched;
    }

    const Colour colour = m_colour;
    const auto method = [ colour ]() -> std::optional< DemosaicMethod >
    {
        switch( colour )
        {
            case Colour::MalvarHeCutler:
                return DemosaicMethod::Mhc;
            case Colour::Vng:
                return DemosaicMethod::Vng;
            case Colour::Gbtf:
                return DemosaicMethod::Gbtf;
            case Colour::Ri:
                return DemosaicMethod::Ri;
            case Colour::Mlri:
                return DemosaicMethod::Mlri;
            default:
                return std::nullopt;
        }
    }();
    if( source.channels() == 1 && !isMono( fourcc ) && method )
    {
        demosaic( source, a_image.m_pixels, bayerPattern( fourcc ), *method );
    }
    else if( source.channels() == 1 && !isMono( fourcc ) && colour != Colour::Raw )
    {
        int code = cv::COLOR_BayerBG2BGR_EA;
        switch( colour )
        {
            case Colour::Bilinear:
                code = cv::COLOR_BayerBG2BGR;
                break;
            case Colour::Grey:
                code = cv::COLOR_BayerBG2GRAY;
                break;
            default:
                break;
        }

        cv::demosaicing( source, a_image.m_pixels, code + bayerOffset( fourcc ) );
    }
    else if( source.channels() == 4 )
    {
        cv::cvtColor( source, a_image.m_pixels, cv::COLOR_BGRA2BGR );
    }
    else if( fourcc == V4L2_PIX_FMT_RGB24 )
    {
        cv::cvtColor( source, a_image.m_pixels, cv::COLOR_RGB2BGR );
    }
    else
    {
        source.copyTo( a_image.m_pixels );
    }

    // False colour: the brightness through a palette.
    static const int sm_maps[] = { -1, cv::COLORMAP_TURBO, cv::COLORMAP_VIRIDIS, cv::COLORMAP_INFERNO, cv::COLORMAP_HOT, cv::COLORMAP_JET };
    const int palette = std::clamp( m_palette.load(), 0, int( std::size( sm_maps ) ) - 1 );
    if( palette > 0 )
    {
        if( a_image.m_pixels.channels() == 3 )
        {
            cv::cvtColor( a_image.m_pixels, m_colourPixels, cv::COLOR_BGR2GRAY );
            cv::applyColorMap( m_colourPixels, a_image.m_pixels, sm_maps[ palette ] );
        }
        else
        {
            cv::applyColorMap( a_image.m_pixels, m_colourPixels, sm_maps[ palette ] );
            std::swap( a_image.m_pixels, m_colourPixels );
        }
    }

    if( highlight )
    {
        highlightClipped( raw, a_image );
    }
}

void FrameSource::highlightClipped( const cv::Mat& a_raw, ViewImage& a_image )
{
    // A pixel is clipped when any of its channels is.
    if( a_raw.channels() == 1 )
    {
        cv::compare( a_raw, double( a_image.m_levels.m_clip ), m_high, cv::CMP_GE );
    }
    else
    {
        cv::split( a_raw, m_planes );
        cv::max( m_planes[ 0 ], m_planes[ 1 ], m_extreme );
        cv::max( m_extreme, m_planes[ 2 ], m_extreme );
        cv::compare( m_extreme, double( a_image.m_levels.m_clip ), m_high, cv::CMP_GE );
    }

    if( cv::countNonZero( m_high ) == 0 )
    {
        return;
    }

    if( a_image.m_pixels.channels() == 1 )
    {
        cv::cvtColor( a_image.m_pixels, m_colourPixels, cv::COLOR_GRAY2BGR );
        std::swap( a_image.m_pixels, m_colourPixels );
    }

    // Red, or magenta over a palette (which may have red in it).
    a_image.m_pixels.setTo( m_palette > 0 ? cv::Scalar( 255, 0, 255 ) : cv::Scalar( 0, 0, 255 ), m_high );
}
