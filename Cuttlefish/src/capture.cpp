#include "capture.h"
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <sepia/pixelformat.h>
#include <sepia/reader.h>

namespace
{
    // FITS: 80 character header cards in blocks of 2880 bytes, the data big-endian, padded to 2880 too.
    constexpr size_t sm_fitsBlock = 2880;

    class FitsHeader
    {
    public:
        void number( const char* a_key, const std::string& a_value, const char* a_comment = "" )
        {
            char card[ 81 ];
            std::snprintf( card, sizeof( card ), "%-8.8s= %20s%s%s", a_key, a_value.c_str(), *a_comment ? " / " : "", a_comment );
            add( card );
        }

        void integer( const char* a_key, long long a_value, const char* a_comment = "" )
        {
            number( a_key, std::to_string( a_value ), a_comment );
        }

        void real( const char* a_key, double a_value, const char* a_comment = "" )
        {
            char value[ 32 ];
            std::snprintf( value, sizeof( value ), "%.10G", a_value );
            number( a_key, value, a_comment );
        }

        void logical( const char* a_key, bool a_value, const char* a_comment = "" )
        {
            number( a_key, a_value ? "T" : "F", a_comment );
        }

        // Strings in quotes, at least 8 characters inside them; quotes doubled.
        void text( const char* a_key, const std::string& a_value, const char* a_comment = "" )
        {
            std::string quoted;
            for( const char c : a_value.substr( 0, 60 ) )
            {
                quoted += c == '\'' ? std::string( "''" ) : std::string( 1, c );
            }

            while( quoted.size() < 8 )
            {
                quoted += ' ';
            }

            char card[ 81 ];
            std::snprintf( card, sizeof( card ), "%-8.8s= '%s'%s%s", a_key, quoted.c_str(), *a_comment ? " / " : "", a_comment );
            add( card );
        }

        std::string finish()
        {
            add( "END" );
            m_text.resize( ( m_text.size() + sm_fitsBlock - 1 ) / sm_fitsBlock * sm_fitsBlock, ' ' );
            return m_text;
        }

    private:
        void add( const char* a_card )
        {
            std::string card( a_card );
            card.resize( 80, ' ' );
            m_text += card;
        }

        std::string m_text;
    };

    const char* bayerPattern( uint32_t a_fourcc )
    {
        switch( a_fourcc )
        {
            case V4L2_PIX_FMT_SRGGB8:
            case V4L2_PIX_FMT_SRGGB16:
                return "RGGB";
            case V4L2_PIX_FMT_SGRBG8:
            case V4L2_PIX_FMT_SGRBG16:
                return "GRBG";
            case V4L2_PIX_FMT_SGBRG8:
            case V4L2_PIX_FMT_SGBRG16:
                return "GBRG";
            case V4L2_PIX_FMT_SBGGR8:
            case V4L2_PIX_FMT_SBGGR16:
                return "BGGR";
            default:
                return nullptr;
        }
    }

    // SER's colour IDs.
    int serColour( uint32_t a_fourcc, uint32_t a_bpp )
    {
        switch( a_fourcc )
        {
            case V4L2_PIX_FMT_SRGGB8:
            case V4L2_PIX_FMT_SRGGB16:
                return 8;
            case V4L2_PIX_FMT_SGRBG8:
            case V4L2_PIX_FMT_SGRBG16:
                return 9;
            case V4L2_PIX_FMT_SGBRG8:
            case V4L2_PIX_FMT_SGBRG16:
                return 10;
            case V4L2_PIX_FMT_SBGGR8:
            case V4L2_PIX_FMT_SBGGR16:
                return 11;
            case V4L2_PIX_FMT_RGB24:
                return 100;
            default:
                return a_bpp >= 24 ? 101 : 0; // BGR, or mono
        }
    }

    // .NET ticks (100 ns since the year 1), as SER keeps its times.
    uint64_t ticksOf( uint32_t a_tvSec, uint32_t a_tvUsec, long a_offsetSeconds = 0 )
    {
        constexpr uint64_t sm_unixEpoch = 62135596800ULL;
        return ( uint64_t( int64_t( a_tvSec ) + a_offsetSeconds ) + sm_unixEpoch ) * 10000000ULL + uint64_t( a_tvUsec ) * 10ULL;
    }

    void put32( std::vector< uint8_t >& a_bytes, size_t a_at, uint32_t a_value )
    {
        for( int i = 0; i < 4; i++ )
        {
            a_bytes[ a_at + i ] = uint8_t( a_value >> ( 8 * i ) );
        }
    }

    void put64( std::vector< uint8_t >& a_bytes, size_t a_at, uint64_t a_value )
    {
        for( int i = 0; i < 8; i++ )
        {
            a_bytes[ a_at + i ] = uint8_t( a_value >> ( 8 * i ) );
        }
    }

    constexpr size_t sm_serHeader = 178;
    constexpr size_t sm_maxQueued = size_t( 1 ) << 30;
}

std::string writeFits( const std::string& a_path, const cv::Mat& a_image, uint32_t a_fourcc, const CaptureInfo& a_info )
{
    const int depth = a_image.depth();
    const int channels = a_image.channels();
    if( a_image.empty() || ( channels != 1 && channels != 3 ) || ( depth != CV_8U && depth != CV_16U && depth != CV_32F ) )
    {
        return "this kind of image can not be saved as FITS";
    }

    FitsHeader header;
    header.logical( "SIMPLE", true, "conforms to FITS" );
    header.integer( "BITPIX", depth == CV_8U ? 8 : depth == CV_16U ? 16
                                                                   : -32 );
    header.integer( "NAXIS", channels == 1 ? 2 : 3 );
    header.integer( "NAXIS1", a_image.cols );
    header.integer( "NAXIS2", a_image.rows );
    if( channels == 3 )
    {
        header.integer( "NAXIS3", 3, "red, green, blue" );
    }

    if( depth == CV_16U )
    {
        header.real( "BZERO", 32768, "unsigned 16 bit" );
        header.real( "BSCALE", 1 );
    }

    header.text( "ROWORDER", "TOP-DOWN" );
    if( a_info.m_tvSec != 0 )
    {
        const std::time_t seconds = a_info.m_tvSec;
        std::tm utc{};
        gmtime_r( &seconds, &utc );
        char date[ 48 ];
        const size_t length = std::strftime( date, sizeof( date ), "%Y-%m-%dT%H:%M:%S", &utc );
        std::snprintf( date + length, sizeof( date ) - length, ".%06u", a_info.m_tvUsec );
        header.text( "DATE-OBS", date, "UTC, from the stream" );
    }

    if( a_info.m_exposureSeconds >= 0 )
    {
        header.real( "EXPTIME", a_info.m_exposureSeconds, "seconds" );
        header.real( "EXPOSURE", a_info.m_exposureSeconds, "seconds" );
    }

    if( a_info.m_gain >= 0 )
    {
        header.real( "GAIN", a_info.m_gain );
    }

    if( a_info.m_offset >= 0 )
    {
        header.real( "OFFSET", a_info.m_offset );
    }

    if( a_info.m_temperature > -999 )
    {
        header.real( "CCD-TEMP", a_info.m_temperature, "degrees C" );
    }

    if( a_info.m_binning > 0 )
    {
        header.integer( "XBINNING", a_info.m_binning );
        header.integer( "YBINNING", a_info.m_binning );
    }

    if( a_info.m_offsetX >= 0 && a_info.m_offsetY >= 0 )
    {
        header.integer( "XORGSUBF", a_info.m_offsetX, "subframe origin on the sensor, binned pixels" );
        header.integer( "YORGSUBF", a_info.m_offsetY, "subframe origin on the sensor, binned pixels" );
    }

    if( !a_info.m_instrument.empty() )
    {
        header.text( "INSTRUME", a_info.m_instrument );
    }

    const char* pattern = channels == 1 ? bayerPattern( a_fourcc ) : nullptr;
    if( pattern )
    {
        header.text( "BAYERPAT", pattern );
        header.integer( "XBAYROFF", 0 );
        header.integer( "YBAYROFF", 0 );
    }

    header.text( "IMAGETYP", a_info.m_imageType );
    if( a_info.m_frameNumber != 0 )
    {
        header.integer( "FRAME", a_info.m_frameNumber, "the camera's frame number" );
    }

    if( a_info.m_stacked > 0 )
    {
        header.integer( "STACKCNT", a_info.m_stacked, "frames averaged" );
    }

    if( a_info.m_drizzle > 1 )
    {
        header.real( "DRIZZLE", a_info.m_drizzle, "drizzled: pixels are the camera's divided by this" );
    }

    if( a_info.m_darkSubtracted )
    {
        header.logical( "DARKSUB", true, "a dark frame was subtracted" );
    }

    header.text( "SWCREATE", "Cuttlefish" );
    std::ofstream file( a_path, std::ios::binary );
    if( !file )
    {
        return "can not create " + a_path + ": " + std::strerror( errno );
    }

    const std::string text = header.finish();
    file.write( text.data(), static_cast< std::streamsize >( text.size() ) );
    // Plane by plane (red, green, blue from BGR), row by row, big-endian.
    const int bytes = depth == CV_8U ? 1 : depth == CV_16U ? 2
                                                           : 4;
    std::vector< uint8_t > row( size_t( a_image.cols ) * bytes );
    size_t written = 0;
    for( int plane = 0; plane < channels; plane++ )
    {
        const int channel = channels == 3 ? 2 - plane : 0;
        for( int y = 0; y < a_image.rows; y++ )
        {
            const uint8_t* line = a_image.ptr< uint8_t >( y );
            for( int x = 0; x < a_image.cols; x++ )
            {
                uint8_t* out = &row[ size_t( x ) * bytes ];
                if( depth == CV_8U )
                {
                    out[ 0 ] = line[ x * channels + channel ];
                }
                else if( depth == CV_16U )
                {
                    const uint16_t value = uint16_t( reinterpret_cast< const uint16_t* >( line )[ x * channels + channel ] ^ 0x8000 );
                    out[ 0 ] = uint8_t( value >> 8 );
                    out[ 1 ] = uint8_t( value );
                }
                else
                {
                    uint32_t value;
                    std::memcpy( &value, &reinterpret_cast< const float* >( line )[ x * channels + channel ], 4 );
                    out[ 0 ] = uint8_t( value >> 24 );
                    out[ 1 ] = uint8_t( value >> 16 );
                    out[ 2 ] = uint8_t( value >> 8 );
                    out[ 3 ] = uint8_t( value );
                }
            }

            file.write( reinterpret_cast< const char* >( row.data() ), static_cast< std::streamsize >( row.size() ) );
            written += row.size();
        }
    }

    const std::vector< char > padding( ( sm_fitsBlock - written % sm_fitsBlock ) % sm_fitsBlock, 0 );
    file.write( padding.data(), static_cast< std::streamsize >( padding.size() ) );
    file.close();
    if( !file )
    {
        return "writing " + a_path + " failed";
    }

    return "";
}

std::string captureFolder()
{
    // HOME, or on Windows (where it is not set) USERPROFILE, whose Pictures folder is also the user's.
    const char* home = std::getenv( "HOME" );
    if( !home )
    {
        home = std::getenv( "USERPROFILE" );
    }
    const std::filesystem::path folder = std::filesystem::path( home ? home : "." ) / "Pictures" / "Cuttlefish";
    std::error_code error;
    std::filesystem::create_directories( folder, error );
    return folder.string();
}

std::string captureName( const std::string& a_stream, const std::string& a_suffix )
{
    const auto now = std::chrono::system_clock::now();
    const std::time_t seconds = std::chrono::system_clock::to_time_t( now );
    const int milliseconds = static_cast< int >( std::chrono::duration_cast< std::chrono::milliseconds >( now.time_since_epoch() ).count() % 1000 );
    std::tm local{};
    localtime_r( &seconds, &local );
    char time[ 32 ];
    std::strftime( time, sizeof( time ), "%Y%m%d_%H%M%S", &local );
    char name[ 64 ];
    std::snprintf( name, sizeof( name ), "_%s_%03d", time, milliseconds );
    return a_stream + name + a_suffix;
}

SaveQueue::SaveQueue()
{
    m_thread = std::thread( [ this ]
    { run(); } );
}

SaveQueue::~SaveQueue()
{
    {
        std::lock_guard< std::mutex > lock( m_mutex );
        m_stop = true;
        m_wake.notify_all();
    }

    m_thread.join();
}

void SaveQueue::add( std::function< std::string() > a_job )
{
    std::lock_guard< std::mutex > lock( m_mutex );
    m_jobs.push_back( std::move( a_job ) );
    m_wake.notify_all();
}

std::string SaveQueue::status() const
{
    std::lock_guard< std::mutex > lock( m_mutex );
    return m_status;
}

bool SaveQueue::busy() const
{
    std::lock_guard< std::mutex > lock( m_mutex );
    return m_running || !m_jobs.empty();
}

void SaveQueue::run()
{
    std::unique_lock< std::mutex > lock( m_mutex );
    while( true )
    {
        // Jobs still waiting are done before stopping, so no file is left half written.
        m_wake.wait( lock, [ this ]
        { return m_stop || !m_jobs.empty(); } );
        if( m_jobs.empty() )
        {
            return;
        }

        std::function< std::string() > job = std::move( m_jobs.front() );
        m_jobs.pop_front();
        m_running = true;
        lock.unlock();
        const std::string status = job();
        lock.lock();
        m_running = false;
        m_status = status;
    }
}

Recorder::~Recorder()
{
    stop();
}

bool Recorder::start( const std::string& a_stream, int a_image, const std::string& a_path, const CaptureInfo& a_info )
{
    if( m_recording )
    {
        return false;
    }

    // The threads of a recording that stopped by itself.
    stop();
    {
        std::lock_guard< std::mutex > lock( m_mutex );
        m_queue.clear();
        m_queuedBytes = 0;
        m_readerDone = false;
        m_times.clear();
        m_path = a_path;
        m_error.clear();
    }

    m_stop = false;
    m_written = 0;
    m_dropped = 0;
    m_missed = 0;
    m_bytes = 0;
    m_started = std::chrono::steady_clock::now();
    m_recording = true;
    m_reader = std::thread( [ this, a_stream, a_image, a_path, a_info ]
    { read( a_stream, a_image, a_path, a_info ); } );
    m_writer = std::thread( [ this ]
    { write(); } );
    return true;
}

void Recorder::stop()
{
    m_stop = true;
    if( m_reader.joinable() )
    {
        m_reader.join();
    }

    if( m_writer.joinable() )
    {
        m_writer.join();
    }

    m_recording = false;
}

std::string Recorder::path() const
{
    std::lock_guard< std::mutex > lock( m_mutex );
    return m_path;
}

std::string Recorder::error() const
{
    std::lock_guard< std::mutex > lock( m_mutex );
    return m_error;
}

double Recorder::seconds() const
{
    return std::chrono::duration< double >( std::chrono::steady_clock::now() - m_started ).count();
}

double Recorder::backlog() const
{
    std::lock_guard< std::mutex > lock( m_mutex );
    return double( m_queuedBytes ) / double( sm_maxQueued );
}

void Recorder::fail( const std::string& a_error )
{
    std::lock_guard< std::mutex > lock( m_mutex );
    if( m_error.empty() )
    {
        m_error = a_error;
    }

    m_stop = true;
}

void Recorder::read( std::string a_stream, int a_image, std::string a_path, CaptureInfo a_info )
{
    const auto finish = [ this ]
    {
        std::lock_guard< std::mutex > lock( m_mutex );
        m_readerDone = true;
        m_wake.notify_all();
    };

    sepia::Reader reader( a_stream, 2000 );
    if( !reader.isOpen() )
    {
        fail( "stream " + a_stream + " not found" );
        finish();
        return;
    }

    bool first = true;
    uint32_t width = 0;
    uint32_t height = 0;
    uint32_t bpp = 0;
    uint32_t fourcc = 0;
    uint32_t bitShift = 0;
    uint32_t lastFrame = 0;
    while( !m_stop )
    {
        if( !reader.update( 200 ) )
        {
            continue;
        }

        if( a_image >= int( reader.getGroupHeader()->count ) )
        {
            fail( "the stream has no image " + std::to_string( a_image ) );
            break;
        }

        const sepia::Stream::image_header_t* header = reader.getHeader( a_image );
        const uint8_t* data = reinterpret_cast< const uint8_t* >( reader.getAddress( a_image ) );
        if( !header || !data )
        {
            continue;
        }

        if( first )
        {
            width = header->width;
            height = header->height;
            bpp = header->bpp;
            fourcc = header->fourcc;
            bitShift = header->bit_shift;
            if( bpp != 8 && bpp != 16 && bpp != 24 && bpp != 32 )
            {
                fail( std::to_string( bpp ) + " bits per pixel can not be recorded" );
                break;
            }

            // The header, its frame count and times completed when the recording ends.
            std::vector< uint8_t > bytes( sm_serHeader, 0 );
            std::memcpy( bytes.data(), "LUCAM-RECORDER", 14 );
            put32( bytes, 18, uint32_t( serColour( fourcc, bpp ) ) );
            // 0: little-endian 16 bit data, as the programs reading SER files take it (the specification's
            // name for the field says the opposite, but they follow the first programs that wrote it).
            put32( bytes, 22, 0 );
            put32( bytes, 26, width );
            put32( bytes, 30, height );
            // The sensor's bits when its values are not shifted to the top of 16 bits (12: 0 to 4095).
            const bool lowBits = bpp == 16 && header->bit_shift == 0 && header->bit_depth > 8 && header->bit_depth < 16;
            put32( bytes, 34, lowBits ? header->bit_depth : bpp == 16 ? 16
                                                                      : 8 );
            std::strncpy( reinterpret_cast< char* >( &bytes[ 82 ] ), a_info.m_instrument.c_str(), 39 );
            std::FILE* file = std::fopen( a_path.c_str(), "wb" );
            if( !file || std::fwrite( bytes.data(), 1, bytes.size(), file ) != bytes.size() )
            {
                if( file )
                {
                    std::fclose( file );
                }

                fail( "can not write " + a_path );
                break;
            }

            std::lock_guard< std::mutex > lock( m_mutex );
            m_file = file;
            first = false;
        }
        else
        {
            if( header->width != width || header->height != height || header->bpp != bpp || header->fourcc != fourcc ||
                header->bit_shift != bitShift )
            {
                fail( "the image's size or format changed: recording stopped" );
                break;
            }

            if( header->frame_number > lastFrame + 1 )
            {
                m_missed += header->frame_number - lastFrame - 1;
            }
        }

        lastFrame = header->frame_number;
        // 32 bit images are BGRA: recorded as BGR.
        const size_t pixels = size_t( width ) * height;
        const size_t size = pixels * ( bpp == 32 ? 3 : bpp / 8 );
        std::vector< uint8_t > buffer;
        {
            std::lock_guard< std::mutex > lock( m_mutex );
            if( m_queuedBytes + size > sm_maxQueued )
            {
                m_dropped++;
                continue;
            }

            if( !m_spare.empty() )
            {
                buffer = std::move( m_spare.back() );
                m_spare.pop_back();
            }

            m_queuedBytes += size;
        }

        buffer.resize( size );
        if( bpp == 32 )
        {
            for( size_t i = 0; i < pixels; i++ )
            {
                std::memcpy( &buffer[ i * 3 ], data + i * 4, 3 );
            }
        }
        else
        {
            std::memcpy( buffer.data(), data, size );
        }

        Frame frame;
        frame.m_data = std::move( buffer );
        frame.m_ticks = ticksOf( header->tv_sec, header->tv_usec );
        std::lock_guard< std::mutex > lock( m_mutex );
        m_queue.push_back( std::move( frame ) );
        m_wake.notify_all();
    }

    reader.release();
    finish();
}

void Recorder::write()
{
    std::unique_lock< std::mutex > lock( m_mutex );
    bool failed = false;
    while( true )
    {
        m_wake.wait( lock, [ this ]
        { return m_readerDone || !m_queue.empty(); } );
        if( m_queue.empty() )
        {
            break;
        }

        Frame frame = std::move( m_queue.front() );
        m_queue.pop_front();
        std::FILE* file = m_file;
        lock.unlock();
        if( !failed && file )
        {
            if( std::fwrite( frame.m_data.data(), 1, frame.m_data.size(), file ) == frame.m_data.size() )
            {
                m_written++;
                m_bytes += frame.m_data.size();
            }
            else
            {
                failed = true;
                fail( "writing failed (disk full?): recording stopped" );
            }
        }

        lock.lock();
        if( !failed )
        {
            m_times.push_back( frame.m_ticks );
        }

        m_queuedBytes -= frame.m_data.size();
        if( m_spare.size() < 4 )
        {
            m_spare.push_back( std::move( frame.m_data ) );
        }
    }

    // The times of the frames after them, then their count and the first frame's time in the header.
    std::FILE* file = m_file;
    m_file = nullptr;
    const std::vector< uint64_t > times = m_times;
    lock.unlock();
    if( file )
    {
        std::vector< uint8_t > trailer( times.size() * 8 );
        for( size_t i = 0; i < times.size(); i++ )
        {
            put64( trailer, i * 8, times[ i ] );
        }

        std::fwrite( trailer.data(), 1, trailer.size(), file );
        std::vector< uint8_t > fields( 4 );
        put32( fields, 0, uint32_t( times.size() ) );
        std::fseek( file, 38, SEEK_SET );
        std::fwrite( fields.data(), 1, 4, file );
        if( !times.empty() )
        {
            // UTC in both DateTime (local time to some, UTC in the SER V3b document) and DateTime_UTC: readers go by
            // UTC, and a DateTime of 0 would tell them that there are no frame times after the frames.
            std::vector< uint8_t > dates( 16 );
            put64( dates, 0, times[ 0 ] );
            put64( dates, 8, times[ 0 ] );
            std::fseek( file, 162, SEEK_SET );
            std::fwrite( dates.data(), 1, 16, file );
        }

        if( std::fclose( file ) != 0 )
        {
            fail( "completing the file failed" );
        }
    }

    m_recording = false;
}
