#ifndef CAPTURE_H
#define CAPTURE_H
#include <atomic>
#include <chrono>
#include <cstdio>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <functional>
#include <mutex>
#include <opencv2/core.hpp>
#include <string>
#include <thread>
#include <vector>

// What is known about an image besides its pixels, for the FITS header and the SER file. Values not known are
// negative (or empty).
struct CaptureInfo
{
    std::string m_instrument;
    // UTC, from the stream's image header.
    uint32_t m_tvSec = 0;
    uint32_t m_tvUsec = 0;
    uint32_t m_frameNumber = 0;
    double m_exposureSeconds = -1;
    double m_gain = -1;
    double m_offset = -1;
    double m_temperature = -1000;
    int m_binning = 0;
    // Where the image is on the sensor (its top left pixel, in pixels at its binning), or negative.
    int m_offsetX = -1;
    int m_offsetY = -1;
    // The frames averaged into the image (a stack), or 0 for a single frame; a dark subtracted from them.
    int m_stacked = 0;
    // A drizzled stack's scale (its pixels are the camera's divided by it), or 1.
    double m_drizzle = 1;
    bool m_darkSubtracted = false;
    // "Light", "Dark", ...
    std::string m_imageType = "Light";
};

// Writes a_image (CV_8UC1, CV_16UC1, CV_8UC3/CV_16UC3 as BGR, CV_32FC1 or CV_32FC3 as BGR) to a FITS file, rows
// from the top (ROWORDER TOP-DOWN), colour images as three planes red, green, blue. a_fourcc gives the Bayer
// pattern of single channel colour images (BAYERPAT). Returns an empty string, or what went wrong.
std::string writeFits( const std::string& a_path, const cv::Mat& a_image, uint32_t a_fourcc, const CaptureInfo& a_info );

// The folder images are saved in (~/Pictures/Cuttlefish, made when missing), and a file name in it from the
// stream's name and the local time, e.g. ASI_0_20261222_213015_123.
std::string captureFolder();
std::string captureName( const std::string& a_stream, const std::string& a_suffix );

// Runs jobs (e.g. writing files) one after the other in a thread of its own, keeping the last result's text.
class SaveQueue
{
public:
    SaveQueue();
    ~SaveQueue();
    SaveQueue( const SaveQueue& ) = delete;
    SaveQueue& operator=( const SaveQueue& ) = delete;

    // a_job returns the text to show (e.g. "Saved ..." or what went wrong).
    void add( std::function< std::string() > a_job );
    std::string status() const;
    bool busy() const;

private:
    void run();

    mutable std::mutex m_mutex;
    std::condition_variable m_wake;
    std::deque< std::function< std::string() > > m_jobs;
    bool m_running = false;
    bool m_stop = false;
    std::string m_status;
    std::thread m_thread;
};

// Records every frame of one image of a SepiaStream to a SER file: one thread reads the stream (with its own reader,
// so every frame the writer publishes is seen while it keeps up), another writes the file. Frames wait in memory
// (up to 1 GiB) while the disk is slower; past that they are dropped and counted.
class Recorder
{
public:
    Recorder() = default;
    ~Recorder();
    Recorder( const Recorder& ) = delete;
    Recorder& operator=( const Recorder& ) = delete;

    // Starts recording image a_image of stream a_stream to a_path; false (see error()) if already recording.
    bool start( const std::string& a_stream, int a_image, const std::string& a_path, const CaptureInfo& a_info );
    // Stops, writes what is waiting and completes the file (waits for that).
    void stop();
    // Stops reading frames; what is waiting is written and the file completed in the background.
    void requestStop()
    {
        m_stop = true;
    }

    // Until the file is complete.
    bool recording() const
    {
        return m_recording;
    }

    bool stopping() const
    {
        return m_recording && m_stop;
    }

    std::string path() const;
    // Why recording stopped by itself, or failed to start, or empty.
    std::string error() const;
    uint64_t framesWritten() const
    {
        return m_written;
    }

    // Frames left out because the disk was too slow (dropped), or because the stream had more than this read
    // (missed: gaps in the frame numbers).
    uint64_t framesDropped() const
    {
        return m_dropped;
    }

    uint64_t framesMissed() const
    {
        return m_missed;
    }

    uint64_t bytesWritten() const
    {
        return m_bytes;
    }

    double seconds() const;
    // The share of the 1 GiB of memory in use for waiting frames, 0 to 1.
    double backlog() const;

private:
    struct Frame
    {
        std::vector< uint8_t > m_data;
        uint64_t m_ticks = 0;
    };

    void read( std::string a_stream, int a_image, std::string a_path, CaptureInfo a_info );
    void write();
    void fail( const std::string& a_error );

    mutable std::mutex m_mutex;
    std::condition_variable m_wake;
    std::deque< Frame > m_queue;
    std::vector< std::vector< uint8_t > > m_spare;
    size_t m_queuedBytes = 0;
    bool m_readerDone = false;
    std::FILE* m_file = nullptr;
    std::vector< uint64_t > m_times;
    std::string m_path;
    std::string m_error;
    std::atomic_bool m_recording{ false };
    std::atomic_bool m_stop{ false };
    std::atomic< uint64_t > m_written{ 0 };
    std::atomic< uint64_t > m_dropped{ 0 };
    std::atomic< uint64_t > m_missed{ 0 };
    std::atomic< uint64_t > m_bytes{ 0 };
    std::chrono::steady_clock::time_point m_started;
    std::thread m_reader;
    std::thread m_writer;
};

#endif // CAPTURE_H
