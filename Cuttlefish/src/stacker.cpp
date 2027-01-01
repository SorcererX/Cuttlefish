#include "stacker.h"
#include "merge.h"
#include <algorithm>
#include <chrono>
#include <cmath>
#include <sepia/pixelformat.h>
#include <opencv2/imgproc.hpp>
#include <opencv2/video/tracking.hpp>
#include <vector>

namespace
{
    bool isMono( uint32_t a_fourcc )
    {
        return a_fourcc == V4L2_PIX_FMT_GREY || a_fourcc == V4L2_PIX_FMT_Y16;
    }

    // OpenCV's Bayer codes, named by the second row's second and third pixels (see framesource.cpp).
    int bayerToBgr( uint32_t a_fourcc )
    {
        switch( a_fourcc )
        {
            case V4L2_PIX_FMT_SGRBG8:
            case V4L2_PIX_FMT_SGRBG16:
                return cv::COLOR_BayerGB2BGR;
            case V4L2_PIX_FMT_SBGGR8:
            case V4L2_PIX_FMT_SBGGR16:
                return cv::COLOR_BayerRG2BGR;
            case V4L2_PIX_FMT_SGBRG8:
            case V4L2_PIX_FMT_SGBRG16:
                return cv::COLOR_BayerGR2BGR;
            default:
                return cv::COLOR_BayerBG2BGR;
        }
    }

    // The alignment works on a grey image at most this wide or high.
    constexpr int sm_alignSize = 1024;
    // The reference is made again from the stack after this many frames (more often while the stack is young).
    constexpr int sm_referenceEvery = 8;
    // A frame matching the stack less than this part of the last frames' typical match is left out.
    constexpr double sm_matchShare = 0.6;
    constexpr int sm_matchHistory = 15;
    // A frame covering less than this part of the stack is left out: the scene has moved away from it.
    constexpr double sm_minOverlap = 0.2;
    // A merge needing more memory than this is refused (bytes).
    constexpr double sm_maxMergeBytes = 6e9;
    // The prediction looks at most this many intervals ahead (a long gap: the motion may have changed).
    constexpr double sm_maxAhead = 5.0;

    // The colour (BGR channel) of each pixel of a Bayer image's 2x2 block, by row and column; false if not Bayer.
    bool bayerColours( uint32_t a_fourcc, int a_colours[ 2 ][ 2 ] )
    {
        enum
        {
            B = 0,
            G = 1,
            R = 2
        };

        const auto set = [ & ]( int a_00, int a_01, int a_10, int a_11 )
        {
            a_colours[ 0 ][ 0 ] = a_00;
            a_colours[ 0 ][ 1 ] = a_01;
            a_colours[ 1 ][ 0 ] = a_10;
            a_colours[ 1 ][ 1 ] = a_11;
            return true;
        };

        switch( a_fourcc )
        {
            case V4L2_PIX_FMT_SRGGB8:
            case V4L2_PIX_FMT_SRGGB16:
                return set( R, G, G, B );
            case V4L2_PIX_FMT_SBGGR8:
            case V4L2_PIX_FMT_SBGGR16:
                return set( B, G, G, R );
            case V4L2_PIX_FMT_SGRBG8:
            case V4L2_PIX_FMT_SGRBG16:
                return set( G, R, B, G );
            case V4L2_PIX_FMT_SGBRG8:
            case V4L2_PIX_FMT_SGBRG16:
                return set( G, B, R, G );
            default:
                return false;
        }
    }

    double seconds()
    {
        return std::chrono::duration< double >( std::chrono::steady_clock::now().time_since_epoch() ).count();
    }

    double angleOf( const cv::Matx23d& a_warp )
    {
        return std::atan2( a_warp( 1, 0 ), a_warp( 0, 0 ) );
    }

    cv::Matx23d euclidean( double a_angle, double a_x, double a_y )
    {
        const double c = std::cos( a_angle );
        const double s = std::sin( a_angle );
        return cv::Matx23d( c, -s, a_x, s, c, a_y );
    }
}

Stacker::Stacker()
{
    m_thread = std::thread( [ this ]
    { run(); } );
}

Stacker::~Stacker()
{
    // (m_merge's type is complete here.)
    {
        std::lock_guard< std::mutex > lock( m_mutex );
        m_stop = true;
        m_wake.notify_all();
    }

    m_thread.join();
}

void Stacker::add( const cv::Mat& a_raw, uint32_t a_fourcc, double a_time )
{
    std::lock_guard< std::mutex > lock( m_mutex );
    if( m_pending || m_busy )
    {
        m_status.m_skipped++;
        return;
    }

    a_raw.copyTo( m_input );
    m_inputFourcc = a_fourcc;
    m_inputTime = a_time > 0 ? a_time : seconds();
    m_pending = true;
    m_wake.notify_all();
}

void Stacker::reset()
{
    std::lock_guard< std::mutex > lock( m_mutex );
    m_resetWanted = true;
    m_pending = false;
    m_status = Status();
    m_result.release();
    m_serial++;
}

void Stacker::setMethod( StackMethod a_method, double a_scale, double a_drop )
{
    a_scale = std::clamp( a_scale, 1.0, 4.0 );
    a_drop = std::clamp( a_drop, 0.1, 1.0 );
    {
        std::lock_guard< std::mutex > lock( m_mutex );
        if( a_method == m_wantMethod && a_scale == m_wantScale && a_drop == m_wantDrop )
        {
            return;
        }

        m_wantMethod = a_method;
        m_wantScale = a_scale;
        m_wantDrop = a_drop;
    }

    reset();
}

void Stacker::setWindow( int a_frames )
{
    a_frames = std::max( 0, a_frames );
    {
        std::lock_guard< std::mutex > lock( m_mutex );
        if( a_frames == m_wantWindow )
        {
            return;
        }

        m_wantWindow = a_frames;
    }

    reset();
}

int Stacker::window() const
{
    std::lock_guard< std::mutex > lock( m_mutex );
    return m_wantWindow;
}

StackMethod Stacker::method() const
{
    std::lock_guard< std::mutex > lock( m_mutex );
    return m_wantMethod;
}

double Stacker::drizzleScale() const
{
    std::lock_guard< std::mutex > lock( m_mutex );
    return m_wantScale;
}

double Stacker::drizzleDrop() const
{
    std::lock_guard< std::mutex > lock( m_mutex );
    return m_wantDrop;
}

bool Stacker::hasStack() const
{
    return !m_sum.empty() || m_merge != nullptr || !m_averageSum.empty();
}

bool Stacker::result( cv::Mat& a_stack, uint32_t& a_fourcc, uint64_t& a_serial, int& a_frames, double& a_scale ) const
{
    std::lock_guard< std::mutex > lock( m_mutex );
    if( m_result.empty() || m_serial == a_serial )
    {
        return false;
    }

    m_result.copyTo( a_stack );
    a_fourcc = m_resultFourcc;
    a_serial = m_serial;
    a_frames = m_resultFrames >= 0 ? m_resultFrames : m_status.m_stacked;
    a_scale = m_resultScale;
    return true;
}

Stacker::Status Stacker::status() const
{
    std::lock_guard< std::mutex > lock( m_mutex );
    return m_status;
}

void Stacker::run()
{
    std::unique_lock< std::mutex > lock( m_mutex );
    while( true )
    {
        m_wake.wait( lock, [ this ]
        { return m_stop || m_pending; } );
        if( m_stop )
        {
            return;
        }

        cv::Mat input;
        std::swap( input, m_input );
        const uint32_t fourcc = m_inputFourcc;
        const double time = m_inputTime;
        m_pending = false;
        m_busy = true;
        if( m_resetWanted )
        {
            m_resetWanted = false;
            m_sum.release();
            m_weight.release();
            m_merge.reset();
            m_averageSum.release();
            m_averageFrames.clear();
        }

        lock.unlock();
        stack( input, fourcc, time );
        lock.lock();
        m_busy = false;
        // Its buffer for the next frame.
        if( m_input.empty() )
        {
            m_input = std::move( input );
        }
    }
}

// The frame as floats (BGR for colour, 8-bit scaled to 16-bit levels) in m_frame, and its grey, smaller, with the
// background taken away and slightly blurred, in m_small.
void Stacker::prepare( const cv::Mat& a_raw, uint32_t a_fourcc )
{
    const double scale = a_raw.depth() == CV_8U ? 256.0 : 1.0;
    cv::Mat colour;
    if( a_raw.channels() == 1 && !isMono( a_fourcc ) )
    {
        cv::demosaicing( a_raw, colour, bayerToBgr( a_fourcc ) );
    }
    else if( a_raw.channels() == 4 )
    {
        cv::cvtColor( a_raw, colour, cv::COLOR_BGRA2BGR );
    }
    else if( a_raw.channels() == 3 && a_fourcc == V4L2_PIX_FMT_RGB24 )
    {
        cv::cvtColor( a_raw, colour, cv::COLOR_RGB2BGR );
    }
    else
    {
        colour = a_raw;
    }

    colour.convertTo( m_frame, CV_MAKETYPE( CV_32F, colour.channels() ), scale );
    cv::Mat grey;
    if( m_frame.channels() == 3 )
    {
        cv::cvtColor( m_frame, grey, cv::COLOR_BGR2GRAY );
    }
    else
    {
        grey = m_frame;
    }

    m_scale = std::max( 1.0, double( std::max( grey.cols, grey.rows ) ) / sm_alignSize );
    makeSmall( grey, m_small );
}

void Stacker::makeSmall( const cv::Mat& a_image, cv::Mat& a_small ) const
{
    cv::Mat grey;
    if( a_image.channels() == 3 )
    {
        cv::cvtColor( a_image, grey, cv::COLOR_BGR2GRAY );
    }
    else
    {
        grey = a_image;
    }

    const cv::Size size( std::max( 8, static_cast< int >( grey.cols / m_scale ) ), std::max( 8, static_cast< int >( grey.rows / m_scale ) ) );
    cv::resize( grey, a_small, size, 0, 0, cv::INTER_AREA );

    // The background (the median of a sample) taken away, so the alignment follows the stars and details.
    std::vector< float > sample;
    sample.reserve( 20000 );
    const size_t step = std::max< size_t >( 1, a_small.total() / 20000 );
    for( size_t i = 0; i < a_small.total(); i += step )
    {
        sample.push_back( a_small.at< float >( static_cast< int >( i ) ) );
    }

    std::nth_element( sample.begin(), sample.begin() + sample.size() / 2, sample.end() );
    a_small -= sample[ sample.size() / 2 ];
    a_small = cv::max( a_small, 0.0 );
    cv::GaussianBlur( a_small, a_small, cv::Size( 0, 0 ), 1.0 );
}

cv::Matx23d Stacker::predict( double a_time ) const
{
    const double interval = m_lastTime - m_previousTime;
    if( m_aligned < 2 || interval <= 0 )
    {
        return m_lastWarp;
    }

    // Shift and turn go on as between the last two frames (the turn about the stack's corner, as the warp has it).
    const double ahead = std::clamp( ( a_time - m_lastTime ) / interval, 0.0, sm_maxAhead );
    double turn = angleOf( m_lastWarp ) - angleOf( m_previousWarp );
    turn = std::remainder( turn, 2 * CV_PI );
    return euclidean( angleOf( m_lastWarp ) + ahead * turn, m_lastWarp( 0, 2 ) + ahead * ( m_lastWarp( 0, 2 ) - m_previousWarp( 0, 2 ) ),
                      m_lastWarp( 1, 2 ) + ahead * ( m_lastWarp( 1, 2 ) - m_previousWarp( 1, 2 ) ) );
}

bool Stacker::align( const cv::Matx23d& a_guess, cv::Matx23d& a_warp, double& a_match, double& a_overlap, std::string& a_problem )
{
    // The frame put where the guess says, on the stack: what is left to find is how far the guess is off.
    // (The background is 0, so the empty edges add no false detail.)
    cv::warpAffine( m_small, m_check, cv::Mat( a_guess ), m_reference.size(), cv::INTER_LINEAR | cv::WARP_INVERSE_MAP, cv::BORDER_CONSTANT,
                    cv::Scalar( 0 ) );
    // Little of it on the stack: the scene has moved on, or will have when it is found.
    cv::warpAffine( m_smallOnes, m_checkMask, cv::Mat( a_guess ), m_reference.size(), cv::INTER_NEAREST | cv::WARP_INVERSE_MAP, cv::BORDER_CONSTANT,
                    cv::Scalar( 0 ) );
    const double expected = cv::countNonZero( m_checkMask ) / double( m_checkMask.total() );
    const std::string movedAway = "the scene has moved away from the stack: Restart to stack where it is now";
    if( expected < sm_minOverlap )
    {
        a_problem = movedAway;
        return false;
    }

    double response = 0;
    // The window applied to copies: OpenCV's phaseCorrelate multiplies its inputs by it in place, which would wear
    // the reference away from the edges frame by frame.
    cv::multiply( m_reference, m_window, m_windowedReference );
    cv::multiply( m_check, m_window, m_windowedCheck );
    const cv::Point2d shift = cv::phaseCorrelate( m_windowedReference, m_windowedCheck, cv::noArray(), &response );
    if( response < 0.03 )
    {
        a_problem = expected < 2 * sm_minOverlap ? movedAway : "a frame could not be aligned (clouds, or moved too far?)";
        return false;
    }

    // Further than a quarter of the image from the guess is not the motion: a wrong match (e.g. in a flat or
    // saturated image).
    if( std::hypot( shift.x, shift.y ) > 0.25 * std::min( m_small.cols, m_small.rows ) )
    {
        a_problem = "a frame seemed to move too far: not stacked";
        return false;
    }

    // The guess moved by the shift found (in the stack's pixels), then shift and turn refined (ECC), kept if it
    // matches the stack better: ECC can wander off in images with little detail.
    const cv::Matx23d start( a_guess( 0, 0 ), a_guess( 0, 1 ), a_guess( 0, 0 ) * shift.x + a_guess( 0, 1 ) * shift.y + a_guess( 0, 2 ), a_guess( 1, 0 ),
                             a_guess( 1, 1 ), a_guess( 1, 0 ) * shift.x + a_guess( 1, 1 ) * shift.y + a_guess( 1, 2 ) );
    a_warp = start;
    a_match = match( start, a_overlap );
    try
    {
        cv::Mat refined;
        cv::Mat( start ).convertTo( refined, CV_32F );
        cv::findTransformECC( m_reference, m_small, refined, cv::MOTION_EUCLIDEAN,
                              cv::TermCriteria( cv::TermCriteria::COUNT | cv::TermCriteria::EPS, 60, 1e-5 ), cv::noArray(), 3 );
        // (A cv::Mat made from a Matx is a copy: read the result back element by element.)
        cv::Matx23d candidate;
        for( int row = 0; row < 2; row++ )
        {
            for( int column = 0; column < 3; column++ )
            {
                candidate( row, column ) = refined.at< float >( row, column );
            }
        }

        double overlap = 0;
        const double refinedMatch = match( candidate, overlap );
        if( refinedMatch > a_match )
        {
            a_warp = candidate;
            a_match = refinedMatch;
            a_overlap = overlap;
        }
    }
    catch( const cv::Exception& )
    {
        // The shift alone.
    }

    if( a_overlap < sm_minOverlap )
    {
        a_problem = movedAway;
        return false;
    }

    return true;
}

double Stacker::match( const cv::Matx23d& a_warp, double& a_overlap )
{
    // The frame put on the stack by the warp, compared where it covers it (normalised correlation).
    cv::warpAffine( m_small, m_check, cv::Mat( a_warp ), m_reference.size(), cv::INTER_LINEAR | cv::WARP_INVERSE_MAP, cv::BORDER_CONSTANT,
                    cv::Scalar( 0 ) );
    cv::warpAffine( m_smallOnes, m_checkMask, cv::Mat( a_warp ), m_reference.size(), cv::INTER_NEAREST | cv::WARP_INVERSE_MAP, cv::BORDER_CONSTANT,
                    cv::Scalar( 0 ) );
    a_overlap = cv::countNonZero( m_checkMask ) / double( m_checkMask.total() );
    if( a_overlap <= 0 )
    {
        return 0;
    }

    return cv::computeECC( m_reference, m_check, m_checkMask );
}

void Stacker::stack( const cv::Mat& a_raw, uint32_t a_fourcc, double a_time )
{
    const auto started = std::chrono::steady_clock::now();
    const auto publish = [ & ]( const std::string& a_problem, bool a_stacked, bool a_rejected )
    {
        std::lock_guard< std::mutex > lock( m_mutex );
        m_status.m_problem = a_problem.empty() ? m_note : a_problem;
        m_status.m_stacked += a_stacked ? 1 : 0;
        m_status.m_rejected += a_rejected ? 1 : 0;
        m_status.m_ms = std::chrono::duration< double, std::milli >( std::chrono::steady_clock::now() - started ).count();
    };

    std::string restarted;
    if( hasStack() && ( a_raw.size() != m_size || a_raw.type() != m_type || a_fourcc != m_fourcc ) )
    {
        m_sum.release();
        m_weight.release();
        m_merge.reset();
        m_averageSum.release();
        m_averageFrames.clear();
        restarted = "the image's size or format changed: started again";
        std::lock_guard< std::mutex > lock( m_mutex );
        m_status = Status();
    }

    // A raw average is not aligned: after its first frame, raw frames need nothing prepared (colour frames, as BGR).
    const bool plainAverage = hasStack() && m_method == StackMethod::Average;
    if( !plainAverage || !m_averageRaw )
    {
        prepare( a_raw, a_fourcc );
    }

    if( plainAverage )
    {
        // The frame as it is: the stack is simply the mean of the frames.
        addToAverage( a_raw, cv::Point( 0, 0 ) );
    }
    else if( !hasStack() )
    {
        m_size = a_raw.size();
        m_type = a_raw.type();
        m_fourcc = a_fourcc;
        m_small.copyTo( m_reference );
        m_small.copyTo( m_referenceSum );
        m_referenceWeight = cv::Mat::ones( m_small.size(), CV_32F );
        cv::createHanningWindow( m_window, m_reference.size(), CV_32F );
        m_smallOnes = cv::Mat( m_small.size(), CV_8U, cv::Scalar( 255 ) );
        m_ones = cv::Mat::ones( m_frame.size(), CV_32F );
        m_note.clear();
        startMerge( a_raw, a_fourcc );
        if( m_merge )
        {
            m_merge->add( mergeInput( a_raw ), cv::Matx23d( 1, 0, 0, 0, 1, 0 ) );
        }
        else if( m_method == StackMethod::Average )
        {
            addToAverage( a_raw, cv::Point( 0, 0 ) );
        }
        else
        {
            m_frame.copyTo( m_sum );
            m_weight = m_ones.clone();
        }

        m_lastWarp = m_previousWarp = cv::Matx23d( 1, 0, 0, 0, 1, 0 );
        m_lastTime = m_previousTime = a_time;
        m_aligned = 1;
        m_matches.clear();
        m_sinceReference = 0;
        {
            std::lock_guard< std::mutex > lock( m_mutex );
            m_status.m_dx = m_status.m_dy = m_status.m_angle = 0;
            m_status.m_match = 1;
            m_status.m_overlap = 1;
        }
    }
    else
    {
        // From the prediction; if that fails (the motion changed: the mount stopped or was moved), from where the
        // last frame was.
        cv::Matx23d warp;
        double match = 0;
        double overlap = 0;
        std::string problem;
        bool found = align( predict( a_time ), warp, match, overlap, problem );
        if( !found && m_aligned >= 2 )
        {
            std::string again;
            found = align( m_lastWarp, warp, match, overlap, again );
        }

        if( !found )
        {
            publish( problem, false, true );
            return;
        }

        // A frame that matches much worse than the last ones (clouds, a wrong match, a bump during the exposure).
        if( m_matches.size() >= 3 )
        {
            std::vector< double > sorted = m_matches;
            std::nth_element( sorted.begin(), sorted.begin() + sorted.size() / 2, sorted.end() );
            if( match < sm_matchShare * sorted[ sorted.size() / 2 ] )
            {
                {
                    std::lock_guard< std::mutex > lock( m_mutex );
                    m_status.m_match = match;
                }

                publish( "a frame did not match the stack well (clouds, or it moved during the exposure?): not stacked", false, true );
                return;
            }
        }

        m_matches.push_back( match );
        if( static_cast< int >( m_matches.size() ) > sm_matchHistory )
        {
            m_matches.erase( m_matches.begin() );
        }

        m_previousWarp = m_lastWarp;
        m_previousTime = m_lastTime;
        m_lastWarp = warp;
        m_lastTime = a_time;
        m_aligned++;
        // Into the reference: the frame's small grey, put on the stack (from the debayered frame, so the same with
        // and without drizzle).
        cv::warpAffine( m_small, m_check, cv::Mat( warp ), m_reference.size(), cv::INTER_LINEAR | cv::WARP_INVERSE_MAP, cv::BORDER_CONSTANT, cv::Scalar( 0 ) );
        cv::warpAffine( cv::Mat::ones( m_small.size(), CV_32F ), m_windowedCheck, cv::Mat( warp ), m_reference.size(), cv::INTER_LINEAR | cv::WARP_INVERSE_MAP,
                        cv::BORDER_CONSTANT, cv::Scalar( 0 ) );
        m_referenceSum += m_check;
        m_referenceWeight += m_windowedCheck;

        // From the small image's pixels to the frame's: x = s (x' + 0.5) - 0.5.
        const double s = m_scale;
        const double r00 = warp( 0, 0 );
        const double r01 = warp( 0, 1 );
        const double r10 = warp( 1, 0 );
        const double r11 = warp( 1, 1 );
        const double c = 0.5 * ( s - 1 );
        cv::Mat full = ( cv::Mat_< double >( 2, 3 ) << r00, r01, s * warp( 0, 2 ) + c - c * ( r00 + r01 ), r10, r11, s * warp( 1, 2 ) + c - c * ( r10 + r11 ) );
        if( m_merge )
        {
            m_merge->add( mergeInput( a_raw ), cv::Matx23d( full ) );
        }
        else
        {
            cv::warpAffine( m_frame, m_warped, full, m_frame.size(), cv::INTER_LINEAR | cv::WARP_INVERSE_MAP, cv::BORDER_CONSTANT, cv::Scalar::all( 0 ) );
            cv::warpAffine( m_ones, m_warpedWeight, full, m_frame.size(), cv::INTER_LINEAR | cv::WARP_INVERSE_MAP, cv::BORDER_CONSTANT, cv::Scalar( 0 ) );
            m_sum += m_warped;
            m_weight += m_warpedWeight;
        }

        std::lock_guard< std::mutex > lock( m_mutex );
        m_status.m_dx = full.at< double >( 0, 2 );
        m_status.m_dy = full.at< double >( 1, 2 );
        m_status.m_angle = std::atan2( r10, r00 ) * 180.0 / CV_PI;
        m_status.m_match = match;
        m_status.m_overlap = overlap;
    }

    // The mean, where at least part of a frame fell.
    cv::Mat mean;
    if( m_merge )
    {
        mean = m_merge->mean();
    }
    else if( m_method == StackMethod::Average )
    {
        mean = averageMean();
    }
    else
    {
        cv::Mat weight = cv::max( m_weight, 1e-3 );
        if( m_sum.channels() == 3 )
        {
            cv::Mat weights;
            cv::merge( std::vector< cv::Mat >{ weight, weight, weight }, weights );
            cv::divide( m_sum, weights, mean );
        }
        else
        {
            cv::divide( m_sum, weight, mean );
        }
    }

    // Frames are aligned to the stack's small grey: less noisy than one frame. Its edges, where few frames fell,
    // count less in the alignment through the window.
    if( !plainAverage && ++m_sinceReference >= std::min( sm_referenceEvery, std::max( 1, m_aligned / 2 ) ) )
    {
        cv::divide( m_referenceSum, cv::max( m_referenceWeight, 1e-3 ), m_reference );
        m_sinceReference = 0;
    }

    cv::Mat result;
    if( mean.depth() == CV_16U )
    {
        result = std::move( mean );
    }
    else
    {
        mean.convertTo( result, CV_MAKETYPE( CV_16U, mean.channels() ) );
    }

    {
        std::lock_guard< std::mutex > lock( m_mutex );
        m_result = std::move( result );
        m_resultFourcc = m_method == StackMethod::Average ? m_averageFourcc : mean.channels() == 3 ? V4L2_PIX_FMT_BGR48 : V4L2_PIX_FMT_Y16;
        m_resultFrames = m_method == StackMethod::Average && m_averageWindow > 0 ? static_cast< int >( m_averageFrames.size() ) : -1;
        m_resultScale = m_merge ? m_merge->settings().scale : 1.0;
        m_status.m_drizzle = m_resultScale;
        m_status.m_method = m_method;
        m_serial++;
    }

    publish( restarted, true, false );
}

void Stacker::startMerge( const cv::Mat& a_raw, uint32_t a_fourcc )
{
    m_merge.reset();
    m_averageSum.release();
    m_averageCount.release();
    m_averageFrames.clear();
    MergeSettings settings;
    {
        std::lock_guard< std::mutex > lock( m_mutex );
        m_method = m_wantMethod;
        settings.scale = m_wantScale;
        settings.drop = m_wantDrop;
        m_averageWindow = m_wantWindow;
    }

    if( m_method == StackMethod::Debayer )
    {
        return;
    }

    int colours[ 2 ][ 2 ];
    const bool bayer = a_raw.channels() == 1 && bayerColours( a_fourcc, colours );
    const bool raw = a_raw.channels() == 1 && ( bayer || isMono( a_fourcc ) );
    const int channels = raw ? 1 : 3;
    if( m_method == StackMethod::Average )
    {
        // Raw frames as they are (the stack keeps their format at 16 bits); others (colour) as m_frame, BGR.
        m_averageRaw = raw;
        m_averageScale = raw && a_raw.depth() == CV_8U ? 256.0 : 1.0;
        m_averageFourcc = V4L2_PIX_FMT_BGR48;
        if( raw )
        {
            switch( a_fourcc )
            {
                case V4L2_PIX_FMT_SRGGB8:
                case V4L2_PIX_FMT_SRGGB16:
                    m_averageFourcc = V4L2_PIX_FMT_SRGGB16;
                    break;
                case V4L2_PIX_FMT_SBGGR8:
                case V4L2_PIX_FMT_SBGGR16:
                    m_averageFourcc = V4L2_PIX_FMT_SBGGR16;
                    break;
                case V4L2_PIX_FMT_SGRBG8:
                case V4L2_PIX_FMT_SGRBG16:
                    m_averageFourcc = V4L2_PIX_FMT_SGRBG16;
                    break;
                case V4L2_PIX_FMT_SGBRG8:
                case V4L2_PIX_FMT_SGBRG16:
                    m_averageFourcc = V4L2_PIX_FMT_SGBRG16;
                    break;
                default:
                    m_averageFourcc = V4L2_PIX_FMT_Y16;
                    break;
            }
        }

        // The window's frames are kept to take them out again: refuse windows that would take too much memory.
        const double frameBytes = double( raw ? a_raw.total() * a_raw.elemSize() : m_frame.total() * m_frame.elemSize() );
        if( m_averageWindow > 0 && m_averageWindow * frameBytes > sm_maxMergeBytes )
        {
            const int fits = std::max( 1, static_cast< int >( sm_maxMergeBytes / frameBytes ) );
            char text[ 160 ];
            std::snprintf( text, sizeof( text ), "a window of %d frames of this size would need %.1f GB: the last %d instead", m_averageWindow,
                           m_averageWindow * frameBytes / 1e9, fits );
            m_note = text;
            m_averageWindow = fits;
        }

        const int planes = raw ? 1 : 3;
        m_averageSum = cv::Mat::zeros( a_raw.size(), CV_MAKETYPE( CV_64F, planes ) );
        m_averageCount = cv::Mat::zeros( a_raw.size(), CV_32S );
        return;
    }

    if( !raw && m_method != StackMethod::Drizzle )
    {
        m_note = "this merge takes raw (Bayer or mono) frames: drizzled instead";
        m_method = StackMethod::Drizzle;
    }

    settings.method = m_method == StackMethod::Drizzle ? MergeMethod::Drizzle : m_method == StackMethod::Kernel ? MergeMethod::Kernel : MergeMethod::Wronski;
    if( !mergeAvailable( settings.method ) )
    {
        m_note = "Wronski's merge is not built in (SEPIA_WRONSKI): stacked without merging";
        m_method = StackMethod::Debayer;
        return;
    }

    // Floats per output pixel: Drizzle sums and weights; Kernel five sums per colour; Wronski sums, weights and the
    // accumulated robustness (and its reference frame, small beside them).
    const int out = bayer || channels == 3 ? 3 : 1;
    const int floats = settings.method == MergeMethod::Drizzle ? out + ( bayer || channels == 1 ? out : 1 )
                       : settings.method == MergeMethod::Kernel ? 5 * out
                                                                 : 2 * out + 1;
    const double bytes = 4.0 * floats * settings.scale * settings.scale * double( a_raw.total() );
    if( bytes > sm_maxMergeBytes )
    {
        char text[ 200 ];
        std::snprintf( text, sizeof( text ), "merging %dx%d at %.3gx would need %.1f GB: stacked without merging", a_raw.cols, a_raw.rows, settings.scale,
                       bytes / 1e9 );
        m_note = text;
        m_method = StackMethod::Debayer;
        return;
    }

    m_mergeRaw = raw;
    m_merge = std::make_unique< Merge >( settings, a_raw.size(), channels, bayer ? colours : nullptr );
}

const cv::Mat& Stacker::mergeInput( const cv::Mat& a_raw )
{
    if( m_mergeRaw )
    {
        a_raw.convertTo( m_mergeInput, CV_32F, a_raw.depth() == CV_8U ? 256.0 : 1.0 );
        return m_mergeInput;
    }

    return m_frame;
}

void Stacker::average( const cv::Mat& a_frame, cv::Point a_shift, int a_sign )
{
    // Stack pixels (x, y) with frame pixels (x + dx, y + dy) inside the frame.
    const int w = m_averageSum.cols, h = m_averageSum.rows;
    const int x0 = std::max( 0, -a_shift.x ), x1 = std::min( w, w - a_shift.x );
    const int y0 = std::max( 0, -a_shift.y ), y1 = std::min( h, h - a_shift.y );
    if( x1 <= x0 || y1 <= y0 )
    {
        return;
    }

    const cv::Rect stack( x0, y0, x1 - x0, y1 - y0 );
    const cv::Rect frame = stack + a_shift;
    cv::Mat values;
    a_frame( frame ).convertTo( values, m_averageSum.type() );
    cv::Mat sum = m_averageSum( stack ), count = m_averageCount( stack );
    if( a_sign > 0 )
    {
        sum += values;
        count += 1;
    }
    else
    {
        sum -= values;
        count -= 1;
    }
}

void Stacker::addToAverage( const cv::Mat& a_raw, cv::Point a_shift )
{
    // (Whole numbers in 64-bit floats: adding and taking away is exact, nothing builds up.)
    const cv::Mat& frame = m_averageRaw ? a_raw : m_frame;
    average( frame, a_shift, 1 );
    if( m_averageWindow > 0 )
    {
        m_averageFrames.emplace_back( frame.clone(), a_shift );
        while( static_cast< int >( m_averageFrames.size() ) > m_averageWindow )
        {
            average( m_averageFrames.front().first, m_averageFrames.front().second, -1 );
            m_averageFrames.pop_front();
        }
    }
}

cv::Mat Stacker::averageMean() const
{
    const int planes = m_averageSum.channels();
    cv::Mat mean( m_averageSum.size(), CV_MAKETYPE( CV_16U, planes ) );
    cv::parallel_for_( cv::Range( 0, mean.rows ), [ & ]( const cv::Range& a_rows )
    {
        for( int y = a_rows.start; y < a_rows.end; y++ )
        {
            const double* sum = m_averageSum.ptr< double >( y );
            const int* count = m_averageCount.ptr< int >( y );
            uint16_t* out = mean.ptr< uint16_t >( y );
            for( int x = 0; x < mean.cols; x++ )
            {
                for( int c = 0; c < planes; c++ )
                {
                    out[ planes * x + c ] = count[ x ] > 0 ? cv::saturate_cast< uint16_t >( sum[ planes * x + c ] * m_averageScale / count[ x ] ) : 0;
                }
            }
        }
    } );

    return mean;
}
