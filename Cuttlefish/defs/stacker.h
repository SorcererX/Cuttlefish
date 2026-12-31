#ifndef STACKER_H
#define STACKER_H
#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <memory>
#include <mutex>
#include <opencv2/core.hpp>
#include <string>
#include <thread>
#include <vector>

// Live stacking in a thread of its own: each frame given is shown in colour (Bayer images debayered), aligned to the
// stack (shift and rotation, from the stars or any detail), and averaged into it. A frame given while the last one is
// still being stacked is skipped.
//
// The scene may move steadily (drift, the field turning on an alt-az mount): each frame's place is predicted from the
// last ones and their times, so only the change from the prediction is searched for. A frame that does not match the
// stack well enough is left out rather than smearing it.
//
// How frames go into the stack (setMethod()). Debayer: each frame debayered (bilinear) and put on the stack.
// Average: the frames themselves averaged as they are, not aligned or debayered, over the last frames (setWindow())
//   or all; the stack stays a raw image (a Bayer stack is debayered for the view like a frame). The
// others merge the camera's pixels straight onto the stack's grid (the Merge library), as fine as the camera's or
// finer (the scale), Bayer images without debayering, each pixel to its own colour, so frames at different sub-pixel
// places fill in each other's colours and detail finer than a pixel:
// Drizzle: each pixel a small square ("drop"); any frames.
// Kernel: each pixel a Gaussian, wide where the light is even and narrow at stars, satellites and cosmic rays left
//   out; raw (Bayer or mono) frames.
// Wronski: Wronski et al.'s handheld super-resolution merge (patented: see merge.h); raw frames.
enum class StackMethod
{
    Debayer,
    Average,
    Drizzle,
    Kernel,
    Wronski
};

class Merge;

class Stacker
{
public:
    struct Status
    {
        int m_stacked = 0;
        int m_rejected = 0;
        int m_skipped = 0;
        // The last frame's alignment: its shift (in its pixels) and rotation (degrees) from the first.
        double m_dx = 0;
        double m_dy = 0;
        double m_angle = 0;
        double m_ms = 0;
        // How well the last frame matched the stack (0 to 1), and how much of the stack it covered.
        double m_match = 0;
        double m_overlap = 1;
        // The stack's scale (1: the camera's pixels) and how it is made.
        double m_drizzle = 1;
        StackMethod m_method = StackMethod::Debayer;
        // Why the last frame was not stacked, or why the stack started again, or empty.
        std::string m_problem;
    };

    Stacker();
    ~Stacker();
    Stacker( const Stacker& ) = delete;
    Stacker& operator=( const Stacker& ) = delete;

    // a_raw is CV_8UC1/CV_16UC1 (mono or Bayer, by a_fourcc), CV_8UC3 (RGB24 or BGR) or CV_8UC4 (BGRA).
    // a_time: when it was taken, in seconds (any origin), for the prediction of the motion; 0: when it is given.
    void add( const cv::Mat& a_raw, uint32_t a_fourcc, double a_time = 0 );
    // Starts again with the next frame.
    void reset();
    // The method, the scale of the merges (1 to 4) and Drizzle's drops (0.1 to 1 pixel wide); a change starts again.
    void setMethod( StackMethod a_method, double a_scale, double a_drop );
    StackMethod method() const;
    // Average: the stack is the mean of the last a_frames frames (0: of all); a change starts again.
    void setWindow( int a_frames );
    int window() const;
    double drizzleScale() const;
    double drizzleDrop() const;
    // The stack, the mean of the frames: CV_16UC1 (mono, fourcc Y16) or CV_16UC3 (BGR, fourcc BGR48), 8-bit
    // input scaled to 16 bits, a_scale times the frames' size (drizzle; 1: none). Copied into a_stack when newer than
    // a_serial (which is updated); false otherwise.
    bool result( cv::Mat& a_stack, uint32_t& a_fourcc, uint64_t& a_serial, int& a_frames, double& a_scale ) const;
    Status status() const;

private:
    void run();
    void stack( const cv::Mat& a_raw, uint32_t a_fourcc, double a_time );
    void prepare( const cv::Mat& a_raw, uint32_t a_fourcc );
    // The grey of a float image, made smaller, with the background taken away and slightly blurred.
    void makeSmall( const cv::Mat& a_image, cv::Mat& a_small ) const;
    // Starts a merge for the first frame (m_merge), unless the method is Debayer or it cannot be (m_note says why).
    void startMerge( const cv::Mat& a_raw, uint32_t a_fourcc );
    // The frame as the merge takes it: a raw frame as floats (8-bit scaled to 16-bit levels), else m_frame.
    const cv::Mat& mergeInput( const cv::Mat& a_raw );
    // Average: adds (a_sign 1) or takes away (-1) a frame moved by a_shift (stack pixel p is frame pixel p + a_shift;
    // the shifts are 0: the frames are not aligned).
    void average( const cv::Mat& a_frame, cv::Point a_shift, int a_sign );
    // Average: a frame into the stack, the oldest out when there are more than the window.
    void addToAverage( const cv::Mat& a_raw, cv::Point a_shift );
    cv::Mat averageMean() const;
    bool hasStack() const;
    // Where the frame lies on the stack, as a warp from the stack's small pixels to the frame's: a_guess corrected.
    // Its match with the stack in a_match; false, with the reason in a_problem, if it cannot be found.
    bool align( const cv::Matx23d& a_guess, cv::Matx23d& a_warp, double& a_match, double& a_overlap, std::string& a_problem );
    // How well the frame put on the stack by a_warp matches it (0 to 1), and how much of it it covers.
    double match( const cv::Matx23d& a_warp, double& a_overlap );
    // The warp expected at a_time, from the last two aligned frames.
    cv::Matx23d predict( double a_time ) const;

    mutable std::mutex m_mutex;
    std::condition_variable m_wake;
    bool m_stop = false;
    bool m_pending = false;
    bool m_busy = false;
    bool m_resetWanted = false;
    cv::Mat m_input;
    uint32_t m_inputFourcc = 0;
    double m_inputTime = 0;
    Status m_status;
    cv::Mat m_result;
    uint32_t m_resultFourcc = 0;
    uint64_t m_serial = 0;
    double m_resultScale = 1;
    StackMethod m_wantMethod = StackMethod::Debayer;
    int m_wantWindow = 0;
    int m_resultFrames = -1; // the frames in the result when not all of them (Average with a window)
    double m_wantScale = 1;
    double m_wantDrop = 0.7;

    // Only used by the thread.
    cv::Mat m_frame;     // the frame as floats, BGR or grey
    cv::Mat m_small;     // its grey, made smaller, for the alignment
    cv::Mat m_reference; // the stack's small grey: what frames are aligned to
    cv::Mat m_referenceSum;
    cv::Mat m_referenceWeight;
    cv::Mat m_window;
    cv::Mat m_smallOnes;
    cv::Mat m_check;
    cv::Mat m_windowedReference;
    cv::Mat m_windowedCheck;
    cv::Mat m_checkMask;
    // The motion: the last two aligned frames' warps (stack's small pixels to the frame's) and times.
    cv::Matx23d m_lastWarp;
    cv::Matx23d m_previousWarp;
    double m_lastTime = 0;
    double m_previousTime = 0;
    int m_aligned = 0;
    // The matches of the last aligned frames, to tell a frame that does not belong.
    std::vector< double > m_matches;
    int m_sinceReference = 0;
    double m_scale = 1;
    cv::Mat m_sum;
    cv::Mat m_weight;
    // The merge, when the method is not Debayer (instead of m_sum and m_weight).
    std::unique_ptr< Merge > m_merge;
    StackMethod m_method = StackMethod::Debayer;
    cv::Mat m_mergeInput;
    bool m_mergeRaw = false; // the merge takes the raw frames (Bayer or mono), not m_frame
    // Average: sums of the moved frames and how many fell on each pixel; the frames in the window, with their shifts.
    cv::Mat m_averageSum;
    cv::Mat m_averageCount;
    std::deque< std::pair< cv::Mat, cv::Point > > m_averageFrames;
    int m_averageWindow = 0;
    double m_averageScale = 1;      // 256 for 8-bit frames
    uint32_t m_averageFourcc = 0;   // the stack's
    bool m_averageRaw = false;      // averages the raw frames (else m_frame, colour frames)
    // Shown while the stack lasts when there is no other problem (e.g. a merge refused).
    std::string m_note;
    cv::Mat m_ones;
    cv::Mat m_warped;
    cv::Mat m_warpedWeight;
    cv::Size m_size;
    int m_type = -1;
    uint32_t m_fourcc = 0;
    std::thread m_thread;
};

#endif // STACKER_H
