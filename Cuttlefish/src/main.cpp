/*
Copyright (c) 2012-2015, Kai Hugo Hustoft Endresen <kai.endresen@gmail.com>
All rights reserved.

Redistribution and use in source and binary forms, with or without
modification, are permitted provided that the following conditions are met:

1. Redistributions of source code must retain the above copyright notice, this
   list of conditions and the following disclaimer.
2. Redistributions in binary form must reproduce the above copyright notice,
   this list of conditions and the following disclaimer in the documentation
   and/or other materials provided with the distribution.

THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS AND CONTRIBUTORS "AS IS" AND
ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED TO, THE IMPLIED
WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR PURPOSE ARE
DISCLAIMED. IN NO EVENT SHALL THE COPYRIGHT OWNER OR CONTRIBUTORS BE LIABLE FOR
ANY DIRECT, INDIRECT, INCIDENTAL, SPECIAL, EXEMPLARY, OR CONSEQUENTIAL DAMAGES
(INCLUDING, BUT NOT LIMITED TO, PROCUREMENT OF SUBSTITUTE GOODS OR SERVICES;
LOSS OF USE, DATA, OR PROFITS; OR BUSINESS INTERRUPTION) HOWEVER CAUSED AND
ON ANY THEORY OF LIABILITY, WHETHER IN CONTRACT, STRICT LIABILITY, OR TORT
(INCLUDING NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY OUT OF THE USE OF THIS
SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF SUCH DAMAGE.
*/

// Shows the images of a SepiaStream (e.g. a camera of SensorInterface). The frames are converted in this process
// (FrameSource), uploaded to OpenGL textures and drawn with Dear ImGui; size and format may change at any frame.

#include "cameraui.h"
#include "capture.h"
#include "merge.h"
#include "framesource.h"

#include <GLFW/glfw3.h>
#include <GL/glext.h>
#include <imgui.h>
#include <imgui_impl_glfw.h>
#include <imgui_impl_opengl3.h>
#include <imgui_stdlib.h>

#include <algorithm>
#include <filesystem>
#include <atomic>
#include <cfloat>
#include <climits>
#include <cmath>
#include <csignal>
#include <deque>
#include <cstdio>
#include <iostream>
#include <sepia/pixelformat.h>
#include <sepia/comm2/imguimessagereceiver.h>
#include <sepia/comm2/scopedmessagesender.h>
#include <opencv2/core.hpp>
#include <opencv2/imgproc.hpp>
#include <sepia/util/progargs.h>

using sepia::util::ProgArgs;

namespace
{
    // Set by Ctrl+C or SIGTERM: the window then closes as if closed by the user.
    std::atomic_bool g_quit{ false };

    void quitHandler( int )
    {
        g_quit = true;
    }

    void glfwError( int a_error, const char* a_description )
    {
        std::cerr << "GLFW error " << a_error << ": " << a_description << std::endl;
    }

    enum class View
    {
        Left,
        Right,
        Both
    };

    // A texture that follows the size and format of the images uploaded to it.
    class Texture
    {
    public:
        ~Texture()
        {
            if( m_id )
            {
                glDeleteTextures( 1, &m_id );
            }
        }

        void upload( const cv::Mat& a_pixels )
        {
            if( !m_id )
            {
                glGenTextures( 1, &m_id );
                glBindTexture( GL_TEXTURE_2D, m_id );
                glTexParameteri( GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE );
                glTexParameteri( GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE );
            }

            glBindTexture( GL_TEXTURE_2D, m_id );
            glPixelStorei( GL_UNPACK_ALIGNMENT, 1 );
            glPixelStorei( GL_UNPACK_ROW_LENGTH, static_cast< GLint >( a_pixels.step / a_pixels.elemSize() ) );
            const bool grey = a_pixels.channels() == 1;
            const GLenum format = grey ? GL_RED : GL_BGR;
            if( a_pixels.cols != m_width || a_pixels.rows != m_height || grey != m_grey )
            {
                m_width = a_pixels.cols;
                m_height = a_pixels.rows;
                m_grey = grey;
                glTexImage2D( GL_TEXTURE_2D, 0, grey ? GL_R8 : GL_RGB8, m_width, m_height, 0, format, GL_UNSIGNED_BYTE, a_pixels.data );
                // Grey images are stored in one channel and shown in all three.
                const GLint swizzle[] = { GL_RED, grey ? GL_RED : GL_GREEN, grey ? GL_RED : GL_BLUE, GL_ONE };
                glTexParameteriv( GL_TEXTURE_2D, GL_TEXTURE_SWIZZLE_RGBA, swizzle );
            }
            else
            {
                glTexSubImage2D( GL_TEXTURE_2D, 0, 0, 0, m_width, m_height, format, GL_UNSIGNED_BYTE, a_pixels.data );
            }

            glPixelStorei( GL_UNPACK_ROW_LENGTH, 0 );
        }

        // Smooth when shown smaller, sharp pixels when magnified.
        void setFilter( float a_zoom )
        {
            if( !m_id )
            {
                return;
            }

            glBindTexture( GL_TEXTURE_2D, m_id );
            glTexParameteri( GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR );
            glTexParameteri( GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, a_zoom >= 2.0f ? GL_NEAREST : GL_LINEAR );
        }

        ImTextureID id() const
        {
            return static_cast< ImTextureID >( m_id );
        }

        ImVec2 size() const
        {
            return ImVec2( static_cast< float >( m_width ), static_cast< float >( m_height ) );
        }

        bool valid() const
        {
            return m_id && m_width > 0;
        }

    private:
        GLuint m_id = 0;
        int m_width = 0;
        int m_height = 0;
        bool m_grey = false;
    };

    std::string fourccText( uint32_t a_fourcc )
    {
        if( a_fourcc == 0 )
        {
            return "unknown";
        }

        std::string text;
        for( int i = 0; i < 4; i++ )
        {
            const char c = static_cast< char >( ( a_fourcc >> ( 8 * i ) ) & 0xff );
            text += c >= 32 && c < 127 ? c : '?';
        }

        return text;
    }

    // Saving and recording.
    struct Capture
    {
        SaveQueue m_saves;
        Recorder m_recorder;
        int m_darkFrames = 100;
    };

    struct Viewer
    {
        View m_view = View::Left;
        bool m_fit = true;
        float m_zoom = 1.0f;
        bool m_paused = false;
        // The camera settings panel, while SensorInterface answers.
        bool m_showCamera = true;
        // Scroll to apply when the image area is drawn next (after a zoom with the mouse wheel), or negative.
        ImVec2 m_pendingScroll{ -1.0f, -1.0f };
        bool m_histogram = true;
        bool m_histogramLog = true;
        // Stretch levels set by dragging them in the histogram (else automatic), in the input's units, and for
        // which bits per pixel; the midtone between them (0.5 linear, see midtoneTransfer()); which marker is
        // dragged (0 black, 1 white, 2 midtone, -1 none).
        bool m_manualStretch = false;
        uint32_t m_black = 0;
        uint32_t m_white = 255;
        uint32_t m_stretchBpp = 0;
        float m_midtone = 0.5f;
        int m_dragging = -1;
        bool m_highlightClipped = false;
        // A saturation level of the user's instead of the automatic one, in the input's units.
        bool m_customSaturation = false;
        int m_saturationLevel = 0;
        bool m_crosshair = false;
        // The profile along the crosshair shown beside the image (see drawProfile()): none (0), the horizontal one
        // along its row (1) or the vertical one along its column (2); for Bayer images, those of the 2x2 blocks along
        // its pair of rows (3) or columns (4), red, green and blue, instead of the samples (their two colours).
        int m_profile = 0;

        bool horizontalProfile() const
        {
            return m_profile == 1 || m_profile == 3;
        }

        bool profileBlocks() const
        {
            return m_profile >= 3;
        }
        bool m_circles = false;
        // The pixels around the mouse, enlarged m_loupeZoom times, beside it.
        bool m_loupe = false;
        int m_loupeZoom = 8;
        // A Bahtinov mask's spikes in the selection (or the whole image); the stars' sharpness across the image.
        bool m_bahtinov = false;
        bool m_field = false;
        // A distance measured (right-drag): between two points of image m_measureImage, or -1 for none.
        int m_measureImage = -1;
        cv::Point2d m_measureFrom;
        cv::Point2d m_measureTo;
        bool m_measuring = false;
        // The measured image's drizzle scale: the distance is told in camera pixels.
        double m_measureScale = 1;
        // Each image's drizzle scale when drawn last (a stack shown drizzled has more pixels than the frames): the
        // view and what is marked on the image follow a change, so the same area stays in view.
        std::vector< double > m_imageScales;
        // The image stacked last, so the stack starts again when another is shown.
        int m_stackImage = 0;
        // The focus values below the image: of the selection, or of the whole image without one.
        bool m_focus = false;
        // What was measured for them with the last frame (image, and selection or whole image), so their history
        // starts again when it changes.
        int m_focusImage = -1;
        bool m_focusSelection = false;
        // Where the crosshair crosses, as a fraction of the image's width and height.
        ImVec2 m_crossCentre{ 0.5f, 0.5f };
        // The pixel under the mouse when the images were drawn last: the frame's image, or -1.
        int m_hoverImage = -1;
        int m_hoverX = 0;
        int m_hoverY = 0;
        // The selected region in the pixels of image m_selectionImage, or -1 for none; m_selecting while dragged.
        int m_selectionImage = -1;
        cv::Rect m_selection;
        bool m_selecting = false;
        cv::Point m_selectionStart;
        // The region of interest dragged on the sensor map: where the mouse holds it (in sensor pixels from its
        // corner) and where it would go; then where it was sent, shown until the camera reports it (or a while).
        bool m_roiDragging = false;
        cv::Point2d m_roiGrab;
        // The edges taken (sm_roiLeft...), none when it is moved whole; and the region it would become.
        int m_roiEdges = 0;
        cv::Rect m_roiDragStart;
        cv::Rect m_roiDragRect;
        bool m_roiSent = false;
        cv::Rect m_roiSentRect;
        std::chrono::steady_clock::time_point m_roiSentTime;
        // Moved with the arrow keys or resized with the buttons: the region it would be, and when it last changed
        // (it is sent once the keys and buttons rest).
        bool m_roiPending = false;
        cv::Rect m_roiPendingRect;
        std::chrono::steady_clock::time_point m_roiPendingTime;
        // The focus values of the selection over the last minute: (seconds, value).
        std::deque< std::pair< double, float > > m_hfrHistory;
        std::deque< std::pair< double, float > > m_contrastHistory;

        // The image whose focus values are measured: the selected one, else the one shown (with focus on), or -1.
        int measuredImage( size_t a_images ) const
        {
            if( m_selectionImage >= 0 )
            {
                return m_selectionImage;
            }

            if( !( m_focus || m_bahtinov ) || a_images == 0 )
            {
                return -1;
            }

            return shownImage( a_images );
        }

        // The image shown (the left one when both are).
        int shownImage( size_t a_images ) const
        {
            return m_view == View::Right && a_images > 1 ? 1 : 0;
        }

        void clearHistory()
        {
            m_hfrHistory.clear();
            m_contrastHistory.clear();
        }

        void clearMeasure()
        {
            m_measureImage = -1;
            m_measuring = false;
        }

        // The distance measured, its offsets and its angle (counterclockwise from the image's right).
        std::string measureText() const
        {
            const double dx = ( m_measureTo.x - m_measureFrom.x ) / m_measureScale;
            const double dy = ( m_measureTo.y - m_measureFrom.y ) / m_measureScale;
            char text[ 96 ];
            std::snprintf( text, sizeof( text ), "%.1f px  (x %+.0f, y %+.0f)  %.1f\u00b0", std::hypot( dx, dy ), dx, dy, std::atan2( -dy, dx ) * 180.0 / CV_PI );
            return text;
        }

        void clearSelection()
        {
            m_selectionImage = -1;
            m_selection = cv::Rect();
            m_selecting = false;
            m_hfrHistory.clear();
            m_contrastHistory.clear();
        }
    };

    const camera_msgs::Feature* findFeature( const CameraControl& a_camera, const std::string& a_name )
    {
        for( const camera_msgs::Feature& feature : a_camera.features() )
        {
            if( feature.name() == a_name && feature.writable() && feature.type() == camera_msgs::INTEGER )
            {
                return &feature;
            }
        }

        return nullptr;
    }

    // Adds a_feature with a_value to a_changes, if that changes it.
    void addInteger( std::vector< camera_msgs::Feature >& a_changes, const camera_msgs::Feature& a_feature, int64_t a_value )
    {
        if( a_value != a_feature.int_value() )
        {
            camera_msgs::Feature changed = a_feature;
            changed.set_int_value( a_value );
            a_changes.push_back( changed );
        }
    }

    // a_value rounded down to a step of a_feature, and not below its minimum.
    int64_t aligned( int64_t a_value, const camera_msgs::Feature& a_feature )
    {
        const int64_t increment = std::max< int64_t >( 1, a_feature.int_increment() );
        return std::max( a_feature.int_min(), a_value / increment * increment );
    }

    // Makes a_rect of the image the camera sends now its region on the sensor (its offsets are added), as one
    // change: no frame comes with the new size at the old offsets.
    bool setCameraRegion( CameraControl& a_camera, const cv::Rect& a_rect )
    {
        const camera_msgs::Feature* width = findFeature( a_camera, "Width" );
        const camera_msgs::Feature* height = findFeature( a_camera, "Height" );
        const camera_msgs::Feature* offsetX = findFeature( a_camera, "OffsetX" );
        const camera_msgs::Feature* offsetY = findFeature( a_camera, "OffsetY" );
        if( !width || !height || !offsetX || !offsetY )
        {
            return false;
        }

        // Offsets rounded down widen the region by as much, so its right and bottom edges stay. The size comes
        // before the offsets: the new region lies inside the current one.
        const int64_t left = offsetX->int_value() + a_rect.x;
        const int64_t top = offsetY->int_value() + a_rect.y;
        const int64_t x = aligned( left, *offsetX );
        const int64_t y = aligned( top, *offsetY );
        std::vector< camera_msgs::Feature > changes;
        addInteger( changes, *width, aligned( a_rect.width + ( left - x ), *width ) );
        addInteger( changes, *height, aligned( a_rect.height + ( top - y ), *height ) );
        addInteger( changes, *offsetX, x );
        addInteger( changes, *offsetY, y );
        a_camera.setAll( changes, "Region of interest" );
        return true;
    }

    // An integer feature's value, also of a read-only one (WidthMax), or a_default.
    int64_t integerValue( const CameraControl& a_camera, const std::string& a_name, int64_t a_default )
    {
        for( const camera_msgs::Feature& feature : a_camera.features() )
        {
            if( feature.name() == a_name && feature.type() == camera_msgs::INTEGER && feature.available() )
            {
                return feature.int_value();
            }
        }

        return a_default;
    }

    // The sensor with the camera's region of interest on it: a click puts the region's centre there, a drag moves
    // it, the arrow keys step it; the buttons beside it make it larger or smaller about its centre. A drag is sent
    // when the mouse is let go, keys and buttons once they rest. In the camera's (binned) pixels.
    constexpr int sm_roiLeft = 1;
    constexpr int sm_roiRight = 2;
    constexpr int sm_roiTop = 4;
    constexpr int sm_roiBottom = 8;

    void drawRoiMap( CameraControl& a_camera, Viewer& a_viewer, bool a_enabled, float a_scale )
    {
        const camera_msgs::Feature* width = findFeature( a_camera, "Width" );
        const camera_msgs::Feature* height = findFeature( a_camera, "Height" );
        const camera_msgs::Feature* offsetX = findFeature( a_camera, "OffsetX" );
        const camera_msgs::Feature* offsetY = findFeature( a_camera, "OffsetY" );
        if( !width || !height || !offsetX || !offsetY )
        {
            a_viewer.m_roiDragging = false;
            a_viewer.m_roiPending = false;
            return;
        }

        // GenICam cameras lower Width's maximum while the offset is above 0; WidthMax is the sensor's.
        const cv::Rect current( static_cast< int >( offsetX->int_value() ), static_cast< int >( offsetY->int_value() ),
                                static_cast< int >( width->int_value() ), static_cast< int >( height->int_value() ) );
        const int64_t fullWidth = std::max( integerValue( a_camera, "WidthMax", width->int_max() ), int64_t( current.x ) + current.width );
        const int64_t fullHeight = std::max( integerValue( a_camera, "HeightMax", height->int_max() ), int64_t( current.y ) + current.height );
        if( fullWidth <= 0 || fullHeight <= 0 || current.width <= 0 || current.height <= 0 )
        {
            return;
        }

        // The sent region until the camera has it, or for two seconds (the camera may round or refuse it).
        cv::Rect shown = current;
        if( a_viewer.m_roiSent )
        {
            if( current == a_viewer.m_roiSentRect || std::chrono::steady_clock::now() - a_viewer.m_roiSentTime > std::chrono::seconds( 2 ) )
            {
                a_viewer.m_roiSent = false;
            }
            else
            {
                shown = a_viewer.m_roiSentRect;
            }
        }

        if( a_viewer.m_roiPending )
        {
            shown = a_viewer.m_roiPendingRect;
        }

        if( a_viewer.m_roiDragging )
        {
            shown = a_viewer.m_roiDragRect;
        }

        // As wide as the panel less the buttons, at most 140 high (scaled), in the sensor's proportions.
        const ImGuiStyle& style = ImGui::GetStyle();
        const float buttonWidth = ImGui::GetFrameHeight() * 1.3f;
        const float buttonsWidth = 2 * buttonWidth + style.ItemSpacing.x;
        float mapWidth = std::max( 20.0f, ImGui::GetContentRegionAvail().x - buttonsWidth - style.ItemSpacing.x );
        float mapHeight = mapWidth * float( fullHeight ) / float( fullWidth );
        if( mapHeight > 140.0f * a_scale )
        {
            mapHeight = 140.0f * a_scale;
            mapWidth = mapHeight * float( fullWidth ) / float( fullHeight );
        }

        const float perPixel = mapWidth / float( fullWidth );
        ImGui::BeginDisabled( !a_enabled );
        ImGui::InvisibleButton( "roimap", ImVec2( mapWidth, mapHeight ) );
        ImGui::EndDisabled();
        const ImVec2 origin = ImGui::GetItemRectMin();
        const bool activated = ImGui::IsItemActivated();
        const bool active = ImGui::IsItemActive();
        const bool focused = a_enabled && ImGui::IsItemFocused();
        const bool hovered = ImGui::IsItemHovered();
        const bool hoveredDisabled = ImGui::IsItemHovered( ImGuiHoveredFlags_AllowWhenDisabled );
        const ImGuiIO& io = ImGui::GetIO();
        const cv::Point2d mouse( ( io.MousePos.x - origin.x ) / perPixel, ( io.MousePos.y - origin.y ) / perPixel );
        const auto inside = [ & ]( const cv::Rect& a_rect )
        {
            return mouse.x >= a_rect.x && mouse.x < a_rect.x + a_rect.width && mouse.y >= a_rect.y && mouse.y < a_rect.y + a_rect.height;
        };

        // An offset in the camera's steps, keeping the region of a_size on the sensor.
        const auto offsetFor = [ & ]( double a_value, const camera_msgs::Feature& a_offset, int64_t a_full, int a_size )
        {
            const int64_t highest = std::max< int64_t >( 0, a_full - a_size );
            const int64_t value = std::clamp< int64_t >( std::llround( a_value ), 0, highest );
            return static_cast< int >( std::min( aligned( value, a_offset ), highest ) );
        };

        // A size in the camera's steps, between its minimum and the sensor.
        const auto sizeFor = [ & ]( int64_t a_value, const camera_msgs::Feature& a_size, int64_t a_full )
        {
            const int64_t largest = aligned( a_full, a_size );
            return static_cast< int >( std::min( aligned( std::clamp< int64_t >( a_value, a_size.int_min(), largest ), a_size ), largest ) );
        };

        // a_rect as one change, shown until the camera reports it. An offset that grows goes after the size and
        // one that shrinks before it, so each step leaves the region on the sensor.
        const auto send = [ & ]( const cv::Rect& a_rect )
        {
            if( a_rect == current )
            {
                return;
            }

            std::vector< camera_msgs::Feature > changes;
            if( a_rect.x < current.x )
            {
                addInteger( changes, *offsetX, a_rect.x );
            }

            if( a_rect.y < current.y )
            {
                addInteger( changes, *offsetY, a_rect.y );
            }

            addInteger( changes, *width, a_rect.width );
            addInteger( changes, *height, a_rect.height );
            if( a_rect.x > current.x )
            {
                addInteger( changes, *offsetX, a_rect.x );
            }

            if( a_rect.y > current.y )
            {
                addInteger( changes, *offsetY, a_rect.y );
            }

            a_camera.setAll( changes, a_rect.size() == current.size() ? "Region of interest moved" : "Region of interest resized" );
            a_viewer.m_roiSent = true;
            a_viewer.m_roiSentRect = a_rect;
            a_viewer.m_roiSentTime = std::chrono::steady_clock::now();
        };

        // A change from keys or buttons, sent once they rest.
        const auto propose = [ & ]( const cv::Rect& a_rect )
        {
            a_viewer.m_roiPending = true;
            a_viewer.m_roiPendingRect = a_rect;
            a_viewer.m_roiPendingTime = std::chrono::steady_clock::now();
            shown = a_rect;
        };

        // The edges of the region under the mouse: within a few screen pixels of one, along it. A region too
        // small on the map to tell its edges from its inside is only moved.
        const auto edgesAt = [ & ]( const cv::Rect& a_rect )
        {
            const double reach = 4.0 * a_scale / perPixel;
            const double tooSmall = 12.0 * a_scale / perPixel;
            const bool alongX = mouse.x > a_rect.x - reach && mouse.x < a_rect.x + a_rect.width + reach;
            const bool alongY = mouse.y > a_rect.y - reach && mouse.y < a_rect.y + a_rect.height + reach;
            int edges = 0;
            if( alongY && a_rect.width >= tooSmall )
            {
                edges |= std::abs( mouse.x - a_rect.x ) < reach ? sm_roiLeft : 0;
                edges |= std::abs( mouse.x - ( a_rect.x + a_rect.width ) ) < reach ? sm_roiRight : 0;
            }

            if( alongX && a_rect.height >= tooSmall )
            {
                edges |= std::abs( mouse.y - a_rect.y ) < reach ? sm_roiTop : 0;
                edges |= std::abs( mouse.y - ( a_rect.y + a_rect.height ) ) < reach ? sm_roiBottom : 0;
            }

            return edges;
        };

        const auto edgeCursor = []( int a_edges )
        {
            const bool horizontal = a_edges & ( sm_roiLeft | sm_roiRight );
            const bool vertical = a_edges & ( sm_roiTop | sm_roiBottom );
            if( horizontal && vertical )
            {
                const bool falling = ( a_edges & sm_roiLeft ) == 0 ? ( a_edges & sm_roiBottom ) != 0 : ( a_edges & sm_roiTop ) != 0;
                return falling ? ImGuiMouseCursor_ResizeNWSE : ImGuiMouseCursor_ResizeNESW;
            }

            return horizontal ? ImGuiMouseCursor_ResizeEW : ImGuiMouseCursor_ResizeNS;
        };

        if( activated )
        {
            // An edge or corner taken resizes it; inside, it is held where it was taken; a click elsewhere takes it
            // by its centre.
            a_viewer.m_roiDragging = true;
            a_viewer.m_roiPending = false;
            a_viewer.m_roiEdges = edgesAt( shown );
            a_viewer.m_roiDragStart = shown;
            a_viewer.m_roiDragRect = shown;
            a_viewer.m_roiGrab =
                inside( shown ) ? cv::Point2d( mouse.x - shown.x, mouse.y - shown.y ) : cv::Point2d( shown.width / 2.0, shown.height / 2.0 );
        }

        if( a_viewer.m_roiDragging )
        {
            cv::Rect& rect = a_viewer.m_roiDragRect;
            const int edges = a_viewer.m_roiEdges;
            if( edges == 0 )
            {
                rect.x = offsetFor( mouse.x - a_viewer.m_roiGrab.x, *offsetX, fullWidth, rect.width );
                rect.y = offsetFor( mouse.y - a_viewer.m_roiGrab.y, *offsetY, fullHeight, rect.height );
                ImGui::SetMouseCursor( ImGuiMouseCursor_ResizeAll );
            }
            else
            {
                // The edge taken follows the mouse in the camera's steps; the opposite one stays, as far as the
                // steps allow.
                const auto axis = [ & ]( int& a_start, int& a_size, double a_mouse, bool a_low, bool a_high, const camera_msgs::Feature& a_offset,
                                         const camera_msgs::Feature& a_length, int64_t a_full )
                {
                    if( a_low )
                    {
                        const int end = a_start + a_size;
                        const int64_t smallest = std::max< int64_t >( 1, a_length.int_min() );
                        const int start = static_cast< int >( aligned( std::clamp< int64_t >( std::llround( a_mouse ), 0, end - smallest ), a_offset ) );
                        a_size = sizeFor( end - start, a_length, a_full - start );
                        a_start = start;
                    }
                    else if( a_high )
                    {
                        a_size = sizeFor( std::llround( a_mouse ) - a_start, a_length, a_full - a_start );
                    }
                };

                rect = a_viewer.m_roiDragStart;
                axis( rect.x, rect.width, mouse.x, edges & sm_roiLeft, edges & sm_roiRight, *offsetX, *width, fullWidth );
                axis( rect.y, rect.height, mouse.y, edges & sm_roiTop, edges & sm_roiBottom, *offsetY, *height, fullHeight );
                ImGui::SetMouseCursor( edgeCursor( edges ) );
            }

            shown = rect;
            if( !active )
            {
                a_viewer.m_roiDragging = false;
                send( shown );
            }
        }
        else if( hovered && edgesAt( shown ) != 0 )
        {
            ImGui::SetMouseCursor( edgeCursor( edgesAt( shown ) ) );
        }
        else if( hovered && inside( shown ) )
        {
            ImGui::SetMouseCursor( ImGuiMouseCursor_Hand );
        }

        // The arrow keys while the map has the focus (after a click on it): one step of the camera's, with Shift a
        // tenth of the region; held, they repeat.
        if( focused && !a_viewer.m_roiDragging )
        {
            const auto step = [ & ]( const camera_msgs::Feature& a_offset, int a_size )
            {
                const int64_t increment = std::max< int64_t >( 1, a_offset.int_increment() );
                return static_cast< int >( io.KeyShift ? std::max( increment, a_size / 10 / increment * increment ) : increment );
            };

            int dx = 0;
            int dy = 0;
            const ImGuiKey keys[] = { ImGuiKey_LeftArrow, ImGuiKey_RightArrow, ImGuiKey_UpArrow, ImGuiKey_DownArrow };
            for( const ImGuiKey key : keys )
            {
                if( !ImGui::IsKeyPressed( key, true ) )
                {
                    continue;
                }

                if( key == ImGuiKey_LeftArrow || key == ImGuiKey_RightArrow )
                {
                    dx += ( key == ImGuiKey_LeftArrow ? -1 : 1 ) * step( *offsetX, shown.width );
                }
                else
                {
                    dy += ( key == ImGuiKey_UpArrow ? -1 : 1 ) * step( *offsetY, shown.height );
                }
            }

            if( dx != 0 || dy != 0 )
            {
                propose( cv::Rect( offsetFor( shown.x + dx, *offsetX, fullWidth, shown.width ), offsetFor( shown.y + dy, *offsetY, fullHeight, shown.height ),
                                   shown.width, shown.height ) );
            }
        }

        // Larger or smaller about the centre: a quarter more or less, with Shift one step of the camera's.
        const auto resized = [ & ]( int a_growX, int a_growY )
        {
            const auto length = [ & ]( int a_size, int a_grow, const camera_msgs::Feature& a_feature, int64_t a_full )
            {
                if( a_grow == 0 )
                {
                    return a_size;
                }

                const int64_t increment = std::max< int64_t >( 1, a_feature.int_increment() );
                int64_t wanted = io.KeyShift ? a_size + a_grow * increment : a_grow > 0 ? std::llround( a_size * 1.25 )
                                                                                        : std::llround( a_size / 1.25 );
                // At least one step, also where the quarter rounds away.
                const int size = sizeFor( wanted, a_feature, a_full );
                if( size == a_size )
                {
                    wanted = a_size + a_grow * increment;
                }

                return sizeFor( wanted, a_feature, a_full );
            };

            const int newWidth = length( shown.width, a_growX, *width, fullWidth );
            const int newHeight = length( shown.height, a_growY, *height, fullHeight );
            return cv::Rect( offsetFor( shown.x + ( shown.width - newWidth ) / 2.0, *offsetX, fullWidth, newWidth ),
                             offsetFor( shown.y + ( shown.height - newHeight ) / 2.0, *offsetY, fullHeight, newHeight ), newWidth, newHeight );
        };

        ImGui::SameLine();
        ImGui::BeginGroup();
        ImGui::BeginDisabled( !a_enabled || a_viewer.m_roiDragging );
        struct SizeButton
        {
            const char* m_label;
            int m_growX;
            int m_growY;
            const char* m_tooltip;
        };

        static const SizeButton sm_buttons[] = {
            { "+", 1, 1, "Larger: a quarter wider and higher (Shift: one step), about its centre" },
            { "-", -1, -1, "Smaller: a quarter narrower and lower (Shift: one step), about its centre" },
            { "W+", 1, 0, "Wider by a quarter (Shift: one step)" },
            { "W-", -1, 0, "Narrower by a quarter (Shift: one step)" },
            { "H+", 0, 1, "Higher by a quarter (Shift: one step)" },
            { "H-", 0, -1, "Lower by a quarter (Shift: one step)" },
        };

        for( size_t i = 0; i < std::size( sm_buttons ); i++ )
        {
            const SizeButton& button = sm_buttons[ i ];
            if( i % 2 == 1 )
            {
                ImGui::SameLine();
            }

            // Held, it repeats.
            ImGui::PushItemFlag( ImGuiItemFlags_ButtonRepeat, true );
            if( ImGui::Button( button.m_label, ImVec2( buttonWidth, 0 ) ) )
            {
                propose( resized( button.m_growX, button.m_growY ) );
            }

            ImGui::PopItemFlag();
            ImGui::SetItemTooltip( "%s", button.m_tooltip );
        }

        ImGui::EndDisabled();
        ImGui::EndGroup();

        // Sent when keys and buttons have rested a moment, not at each step.
        if( a_viewer.m_roiPending )
        {
            const bool held = ImGui::IsKeyDown( ImGuiKey_LeftArrow ) || ImGui::IsKeyDown( ImGuiKey_RightArrow ) || ImGui::IsKeyDown( ImGuiKey_UpArrow ) ||
                              ImGui::IsKeyDown( ImGuiKey_DownArrow ) || ImGui::IsMouseDown( ImGuiMouseButton_Left );
            if( !held && std::chrono::steady_clock::now() - a_viewer.m_roiPendingTime > std::chrono::milliseconds( 400 ) )
            {
                a_viewer.m_roiPending = false;
                send( shown );
            }
        }

        ImDrawList* draw = ImGui::GetWindowDrawList();
        const ImVec2 end( origin.x + mapWidth, origin.y + mapHeight );
        draw->AddRectFilled( origin, end, IM_COL32( 30, 30, 34, 255 ) );
        // A brighter frame while the arrow keys move the region.
        draw->AddRect( origin, end, focused ? IM_COL32( 110, 170, 255, 255 ) : IM_COL32( 120, 120, 120, 255 ), 0.0f, ImDrawFlags_None,
                       ( focused ? 2.0f : 1.0f ) * a_scale );
        // At least a few screen pixels, so a small region can still be seen and taken.
        const ImVec2 from( origin.x + shown.x * perPixel, origin.y + shown.y * perPixel );
        const ImVec2 to( std::max( from.x + 3.0f * a_scale, origin.x + ( shown.x + shown.width ) * perPixel ),
                         std::max( from.y + 3.0f * a_scale, origin.y + ( shown.y + shown.height ) * perPixel ) );
        const ImU32 colour = a_enabled ? IM_COL32( 255, 220, 60, 255 ) : IM_COL32( 150, 150, 150, 255 );
        draw->AddRectFilled( from, to, ( colour & 0x00ffffff ) | 0x50000000 );
        draw->AddRect( from, to, colour, 0.0f, ImDrawFlags_None, a_scale );
        if( shown != current )
        {
            // Where it is now, while it changes.
            draw->AddRect( ImVec2( origin.x + current.x * perPixel, origin.y + current.y * perPixel ),
                           ImVec2( origin.x + ( current.x + current.width ) * perPixel, origin.y + ( current.y + current.height ) * perPixel ),
                           IM_COL32( 160, 160, 160, 160 ), 0.0f, ImDrawFlags_None, a_scale );
        }

        if( hoveredDisabled && !a_viewer.m_roiDragging )
        {
            ImGui::SetTooltip( a_enabled ? "The sensor and the camera's region of interest.\nClick to centre the region there, or drag it; drag an edge or corner to resize it. It changes when you let go.\nClicked, the arrow keys move it by the camera's step (Shift: a tenth of the region).\nThe buttons beside it resize it."
                                         : "The sensor and the camera's region of interest (the camera of another stream: view its stream to change it)" );
        }

        ImGui::TextDisabled( "%d x %d at %d, %d of %lld x %lld", shown.width, shown.height, shown.x, shown.y, static_cast< long long >( fullWidth ),
                             static_cast< long long >( fullHeight ) );
    }

    // The whole sensor, as one change; offsets 0 first, so the full size fits.
    bool setFullFrame( CameraControl& a_camera )
    {
        const camera_msgs::Feature* width = findFeature( a_camera, "Width" );
        const camera_msgs::Feature* height = findFeature( a_camera, "Height" );
        const camera_msgs::Feature* offsetX = findFeature( a_camera, "OffsetX" );
        const camera_msgs::Feature* offsetY = findFeature( a_camera, "OffsetY" );
        if( !width || !height || !offsetX || !offsetY )
        {
            return false;
        }

        // GenICam cameras lower Width's maximum while the offset is above 0; WidthMax is the sensor's.
        int64_t fullWidth = width->int_max();
        int64_t fullHeight = height->int_max();
        for( const camera_msgs::Feature& feature : a_camera.features() )
        {
            if( feature.name() == "WidthMax" )
            {
                fullWidth = feature.int_value();
            }
            else if( feature.name() == "HeightMax" )
            {
                fullHeight = feature.int_value();
            }
        }

        std::vector< camera_msgs::Feature > changes;
        addInteger( changes, *offsetX, 0 );
        addInteger( changes, *offsetY, 0 );
        addInteger( changes, *width, aligned( fullWidth, *width ) );
        addInteger( changes, *height, aligned( fullHeight, *height ) );
        a_camera.setAll( changes, "Full frame" );
        return true;
    }

    // A line graph of the last minute's values, with their range.
    void drawHistory( const char* a_id, const std::deque< std::pair< double, float > >& a_history, const char* a_overlay, const ImVec2& a_size )
    {
        std::vector< float > values;
        values.reserve( a_history.size() );
        for( const auto& entry : a_history )
        {
            values.push_back( entry.second );
        }

        const auto [ low, high ] = std::minmax_element( values.begin(), values.end() );
        const float margin = std::max( 1e-6f, ( *high - *low ) * 0.1f );
        ImGui::PlotLines( a_id, values.data(), static_cast< int >( values.size() ), 0, a_overlay, *low - margin, *high + margin, a_size );
    }

    // The focus values of the selection, in a strip below the image: the values on the left, the last minute's
    // graph across the rest.
    void drawFocus( const Viewer& a_viewer, const ViewFrame& a_frame, float a_scale )
    {
        const int measured = a_viewer.measuredImage( a_frame.m_images.size() );
        const RegionStats* region =
            measured >= 0 && measured < int( a_frame.m_images.size() ) && a_frame.m_images[ measured ].m_region.m_valid
                ? &a_frame.m_images[ measured ].m_region
                : nullptr;
        ImGui::BeginChild( "focusValues", ImVec2( 300.0f * a_scale, 0 ) );
        ImGui::SeparatorText( a_viewer.m_selectionImage >= 0 ? "Focus: selection" : "Focus: whole image" );
        if( !region )
        {
            ImGui::TextDisabled( a_viewer.m_selecting ? "Selecting..." : "Measuring..." );
            ImGui::EndChild();
            return;
        }

        if( region->m_star )
        {
            // For a Gaussian star, the flux-weighted mean radius is 1.25 sigma and the FWHM 2.35 sigma.
            ImGui::Text( "HFR %.2f px  FWHM ~%.2f px", region->m_hfr, region->m_hfr * 2.3548 / 1.2533 );
            ImGui::SetItemTooltip( "Half-flux radius of the brightest star in the selection; smaller is sharper.\nFWHM estimated for a round star" );
        }
        else
        {
            ImGui::TextDisabled( "No star found (contrast only)" );
        }

        if( region->m_saturated )
        {
            ImGui::TextColored( ImVec4( 1.0f, 0.4f, 0.4f, 1.0f ), "Peak %u: saturated, shorten the exposure", region->m_peak );
        }
        else
        {
            ImGui::Text( "Peak %u", region->m_peak );
        }

        ImGui::Text( "Contrast %.4g", region->m_contrast );
        ImGui::SetItemTooltip( "Sharpness of any detail in the selection; higher is sharper.\nCompare values only for the same selection and subject" );
        ImGui::EndChild();
        ImGui::SameLine();
        const bool star = region->m_star && !a_viewer.m_hfrHistory.empty();
        const auto& history = star ? a_viewer.m_hfrHistory : a_viewer.m_contrastHistory;
        if( history.size() > 1 )
        {
            float best = history.front().second;
            for( const auto& entry : history )
            {
                best = star ? std::min( best, entry.second ) : std::max( best, entry.second );
            }

            char overlay[ 64 ];
            std::snprintf( overlay, sizeof( overlay ), star ? "HFR, last minute (best %.2f)" : "Contrast, last minute (best %.4g)", best );
            drawHistory( "##focus", history, overlay, ImGui::GetContentRegionAvail() );
        }
    }

    // An image to show: its texture and its index in the frame.
    struct Shown
    {
        Texture* m_texture;
        int m_image;
    };

    // The colours of a Bayer fourcc's 2x2 block, in row order (RGGB when it is not one of the four layouts).
    const char* bayerLayout( uint32_t a_fourcc )
    {
        switch( a_fourcc )
        {
            case V4L2_PIX_FMT_SGRBG8:
            case V4L2_PIX_FMT_SGRBG16:
                return "GRBG";
            case V4L2_PIX_FMT_SBGGR8:
            case V4L2_PIX_FMT_SBGGR16:
                return "BGGR";
            case V4L2_PIX_FMT_SGBRG8:
            case V4L2_PIX_FMT_SGBRG16:
                return "GBRG";
            default:
                return "RGGB";
        }
    }

    // The values of a pixel of a_raw, with its colour where it has one (Bayer: the sample's colour in its 2x2 block).
    std::string valuesText( const cv::Mat& a_raw, uint32_t a_fourcc, int a_x, int a_y )
    {
        const auto value = [ & ]( int a_channel ) -> unsigned int
        {
            return a_raw.depth() == CV_16U ? a_raw.ptr< uint16_t >( a_y )[ a_x * a_raw.channels() + a_channel ]
                                           : a_raw.ptr< uint8_t >( a_y )[ a_x * a_raw.channels() + a_channel ];
        };

        char text[ 96 ] = "";
        if( a_raw.channels() == 1 )
        {
            if( a_fourcc == V4L2_PIX_FMT_GREY || a_fourcc == V4L2_PIX_FMT_Y16 )
            {
                std::snprintf( text, sizeof( text ), "%u", value( 0 ) );
            }
            else
            {
                std::snprintf( text, sizeof( text ), "%c %u", bayerLayout( a_fourcc )[ ( a_y & 1 ) * 2 + ( a_x & 1 ) ], value( 0 ) );
            }
        }
        else
        {
            const bool rgb = a_fourcc == V4L2_PIX_FMT_RGB24;
            std::snprintf( text, sizeof( text ), "R %u  G %u  B %u", value( rgb ? 0 : 2 ), value( 1 ), value( rgb ? 2 : 0 ) );
        }

        return text;
    }

    // A profile along the crosshair through an image shown from a_min to a_max on the screen (a_cross: where the
    // crosshair crosses, as a fraction of its width and height), drawn in a strip beside the image area lined up with
    // it, over the part of the image in view (a_viewMin to a_viewMax): the horizontal one (a_horizontal), the values
    // of the crosshair's row, in a strip under the image area (a_stripMin to a_stripMax) rising up; else the vertical
    // one, those of its column, in a strip to its right rising to the right. One line per colour, scaled to the lowest
    // and highest value in view. Bayer images: each sample of the row or column in its own colour, so its two; or with
    // a_blocks, the 2x2 blocks along the pair of rows or columns the crosshair is in, red, green (the two averaged)
    // and blue, at half the resolution.
    void drawProfile( ImDrawList* a_draw, const ViewImage& a_image, bool a_horizontal, bool a_blocks, const ImVec2& a_cross,
                      const ImVec2& a_min, const ImVec2& a_max, const ImVec2& a_viewMin, const ImVec2& a_viewMax,
                      const ImVec2& a_stripMin, const ImVec2& a_stripMax, float a_scale )
    {
        const cv::Mat& raw = a_image.m_raw;
        if( raw.empty() || ( raw.depth() != CV_8U && raw.depth() != CV_16U ) )
        {
            return;
        }

        // The span of the image along the profile that is in view, on the screen.
        const float spanFrom = a_horizontal ? std::max( { a_min.x, a_viewMin.x, a_stripMin.x } ) : std::max( { a_min.y, a_viewMin.y, a_stripMin.y } );
        const float spanTo = a_horizontal ? std::min( { a_max.x, a_viewMax.x, a_stripMax.x } ) : std::min( { a_max.y, a_viewMax.y, a_stripMax.y } );
        if( spanTo <= spanFrom )
        {
            return;
        }

        const int row = std::clamp( static_cast< int >( std::floor( a_cross.y * raw.rows ) ), 0, raw.rows - 1 );
        const int column = std::clamp( static_cast< int >( std::floor( a_cross.x * raw.cols ) ), 0, raw.cols - 1 );
        // Along the profile: its samples, where the image starts on the screen, and the screen pixels per sample;
        // across it: the row or column, and how many there are.
        const int samples = a_horizontal ? raw.cols : raw.rows;
        const float start = a_horizontal ? a_min.x : a_min.y;
        const float pixel = a_horizontal ? ( a_max.x - a_min.x ) / raw.cols : ( a_max.y - a_min.y ) / raw.rows;
        const int across = a_horizontal ? row : column;
        const int acrossCount = a_horizontal ? raw.rows : raw.cols;
        const auto value = [ & ]( int a_along, int a_across, int a_channel ) -> unsigned int
        {
            const int x = a_horizontal ? a_along : a_across;
            const int y = a_horizontal ? a_across : a_along;
            return raw.depth() == CV_16U ? raw.ptr< uint16_t >( y )[ x * raw.channels() + a_channel ]
                                         : raw.ptr< uint8_t >( y )[ x * raw.channels() + a_channel ];
        };

        const auto colourOf = []( char a_colour )
        {
            switch( a_colour )
            {
                case 'R':
                    return IM_COL32( 255, 90, 90, 235 );
                case 'G':
                    return IM_COL32( 90, 230, 90, 235 );
                case 'B':
                    return IM_COL32( 110, 150, 255, 235 );
                default:
                    return IM_COL32( 235, 235, 235, 235 );
            }
        };

        // A line of values: its colour and channel, which samples along the profile (from m_first, every m_step), and
        // the cells averaged for each (along and across from that sample and the first row or column).
        struct Line
        {
            ImU32 m_colour;
            int m_channel;
            int m_first;
            int m_step;
            std::vector< std::pair< int, int > > m_cells;
        };

        std::vector< Line > lines;
        int first = across;
        int count = 1;
        const bool bayer = raw.channels() == 1 && a_image.m_fourcc != V4L2_PIX_FMT_GREY && a_image.m_fourcc != V4L2_PIX_FMT_Y16 && a_image.m_fourcc != 0;
        if( raw.channels() >= 3 )
        {
            const bool rgb = a_image.m_fourcc == V4L2_PIX_FMT_RGB24;
            lines = { { colourOf( 'R' ), rgb ? 0 : 2, 0, 1, { { 0, 0 } } },
                      { colourOf( 'G' ), 1, 0, 1, { { 0, 0 } } },
                      { colourOf( 'B' ), rgb ? 2 : 0, 0, 1, { { 0, 0 } } } };
        }
        else if( !bayer )
        {
            lines = { { colourOf( ' ' ), 0, 0, 1, { { 0, 0 } } } };
        }
        else if( a_blocks && acrossCount >= 2 && samples >= 2 )
        {
            // The block's colours: each from its cells (y and x in the block, so along and across the other way round
            // for a column).
            const char* layout = bayerLayout( a_image.m_fourcc );
            first = std::min( across & ~1, ( acrossCount - 2 ) & ~1 );
            count = 2;
            for( const char colour : { 'R', 'G', 'B' } )
            {
                Line line{ colourOf( colour ), 0, 0, 2, {} };
                for( int cell = 0; cell < 4; cell++ )
                {
                    if( layout[ cell ] == colour )
                    {
                        const int y = cell / 2;
                        const int x = cell % 2;
                        line.m_cells.push_back( a_horizontal ? std::make_pair( x, y ) : std::make_pair( y, x ) );
                    }
                }

                lines.push_back( line );
            }
        }
        else
        {
            // Along a row the block's two colours of that row alternate, along a column those of that column.
            const char* layout = bayerLayout( a_image.m_fourcc );
            for( int at = 0; at < 2; at++ )
            {
                const char colour = a_horizontal ? layout[ ( row & 1 ) * 2 + at ] : layout[ at * 2 + ( column & 1 ) ];
                lines.push_back( { colourOf( colour ), 0, at, 2, { { 0, 0 } } } );
            }
        }

        // A line's value at a sample: its cells' average.
        const auto lineValue = [ & ]( const Line& a_line, int a_at )
        {
            float sum = 0.0f;
            for( const auto& [ along, acrossBy ] : a_line.m_cells )
            {
                sum += static_cast< float >( value( a_at + along, first + acrossBy, a_line.m_channel ) );
            }

            return sum / static_cast< float >( a_line.m_cells.size() );
        };

        // The samples in view (the whole block for blocks), and the lowest and highest value among them.
        const int from = std::clamp( static_cast< int >( std::floor( ( spanFrom - start ) / pixel ) ), 0, samples - 1 );
        const int to = std::clamp( static_cast< int >( std::ceil( ( spanTo - start ) / pixel ) ), from + 1, samples );
        const int last = count == 2 ? std::min( to, samples - 1 ) : to;
        const auto firstOf = [ & ]( const Line& a_line )
        {
            return from + ( ( a_line.m_first - from ) % a_line.m_step + a_line.m_step ) % a_line.m_step;
        };

        float low = FLT_MAX;
        float high = -FLT_MAX;
        for( const Line& line : lines )
        {
            for( int at = firstOf( line ); at < last; at += line.m_step )
            {
                low = std::min( low, lineValue( line, at ) );
                high = std::max( high, lineValue( line, at ) );
            }
        }

        if( high < low )
        {
            return;
        }

        const float range = std::max( 1.0f, high - low );
        const float pad = 3.0f * a_scale;
        char text[ 96 ];
        const char* what = a_horizontal ? ( count == 2 ? "Rows" : "Row" ) : ( count == 2 ? "Columns" : "Column" );
        // The vertical strip is narrow: its range goes on a second line.
        const char* between = a_horizontal ? ": " : "\n";
        if( count == 2 )
        {
            std::snprintf( text, sizeof( text ), "%s %d-%d%s%s%g to %g", what, first, first + 1, a_horizontal ? ", 2x2 blocks" : "", between, low, high );
        }
        else
        {
            std::snprintf( text, sizeof( text ), "%s %d%s%g to %g", what, first, between, low, high );
        }

        // Across the strip: where the lowest and highest values go (horizontal: below the label, which it keeps clear).
        const float base = a_horizontal ? a_stripMax.y - pad : a_stripMin.x + pad;
        const float top = a_horizontal ? a_stripMin.y + ImGui::GetTextLineHeight() + 2 * pad : a_stripMax.x - pad;
        a_draw->PushClipRect( a_horizontal ? ImVec2( spanFrom, a_stripMin.y ) : ImVec2( a_stripMin.x, spanFrom ),
                              a_horizontal ? ImVec2( spanTo, a_stripMax.y ) : ImVec2( a_stripMax.x, spanTo ), true );
        // Each value at its sample's middle (a block's for blocks).
        const float middle = count == 2 ? 1.0f : 0.5f;
        std::vector< ImVec2 > points;
        for( const Line& line : lines )
        {
            points.clear();
            for( int at = firstOf( line ); at < last; at += line.m_step )
            {
                const float along = start + ( at + middle ) * pixel;
                const float height = base + ( lineValue( line, at ) - low ) / range * ( top - base );
                points.push_back( a_horizontal ? ImVec2( along, height ) : ImVec2( height, along ) );
            }

            a_draw->AddPolyline( points.data(), static_cast< int >( points.size() ), line.m_colour, ImDrawFlags_None, a_scale );
        }

        // The label at the top left, on a shade where it may cross the lines (vertical).
        const ImVec2 at = a_horizontal ? ImVec2( spanFrom + pad, a_stripMin.y + pad ) : ImVec2( a_stripMin.x + pad, spanFrom + pad );
        const ImVec2 size = ImGui::CalcTextSize( text );
        a_draw->AddRectFilled( ImVec2( at.x - pad, at.y - pad ), ImVec2( at.x + size.x + pad, at.y + size.y + pad ), IM_COL32( 0, 0, 0, 150 ) );
        a_draw->AddText( at, IM_COL32( 235, 235, 235, 255 ), text );
        a_draw->PopClipRect();
    }

    // The value of a pixel as it came from the stream; also less the dark frame while that is subtracted, or the
    // stack's while it is shown.
    std::string pixelText( const ViewImage& a_image, int a_x, int a_y )
    {
        if( a_image.m_stacked > 0 )
        {
            return "stack " + valuesText( a_image.m_raw, a_image.m_fourcc, a_x, a_y );
        }

        if( !a_image.m_original.empty() )
        {
            const std::string original = valuesText( a_image.m_original, a_image.m_fourcc, a_x, a_y );
            if( a_image.m_raw.channels() == 1 )
            {
                const unsigned int less = a_image.m_raw.depth() == CV_16U ? a_image.m_raw.at< uint16_t >( a_y, a_x ) : a_image.m_raw.at< uint8_t >( a_y, a_x );
                return original + " (" + std::to_string( less ) + " less dark)";
            }

            return original + " (less dark: " + valuesText( a_image.m_raw, a_image.m_fourcc, a_x, a_y ) + ")";
        }

        return valuesText( a_image.m_raw, a_image.m_fourcc, a_x, a_y );
    }

    // The input level that the stretch from a_black to a_white with a_midtone shows as mid grey.
    uint32_t midtoneLevel( uint32_t a_black, uint32_t a_white, float a_midtone )
    {
        return a_black + static_cast< uint32_t >( a_midtone * float( a_white - a_black ) + 0.5f );
    }

    // The histogram of a_levels on a log or linear scale, with the stretch's black and white levels (grey), its
    // midtone and curve (yellow) and the clip level (red).
    void drawHistogram( const ViewImage& a_image, Viewer& a_viewer, bool a_stretch, float a_scale )
    {
        const Levels& levels = a_image.m_levels;
        const ImVec2 size( ImGui::GetContentRegionAvail().x, 90.0f * a_scale );
        const ImVec2 min = ImGui::GetCursorScreenPos();
        const ImVec2 max( min.x + size.x, min.y + size.y );
        ImGui::InvisibleButton( "##histogram", size );
        // Dragging the stretch's black, white or midtone marker (the nearest one) sets it by hand.
        const auto xOf = [ & ]( uint32_t a_value )
        {
            return min.x + float( std::min( a_value, levels.m_top ) ) / float( levels.m_top ) * size.x;
        };

        const float mouseX = ImGui::GetIO().MousePos.x;
        const uint32_t level = static_cast< uint32_t >( std::clamp( ( mouseX - min.x ) / size.x, 0.0f, 1.0f ) * float( levels.m_top - 1 ) + 0.5f );
        if( a_stretch && a_image.m_white > 0 )
        {
            if( ImGui::IsItemActivated() )
            {
                if( !a_viewer.m_manualStretch )
                {
                    a_viewer.m_black = a_image.m_black;
                    a_viewer.m_white = a_image.m_white;
                }

                const float distances[] = { std::abs( mouseX - xOf( a_viewer.m_black ) ), std::abs( mouseX - xOf( a_viewer.m_white ) ),
                                            std::abs( mouseX - xOf( midtoneLevel( a_viewer.m_black, a_viewer.m_white, a_viewer.m_midtone ) ) ) };
                a_viewer.m_dragging = static_cast< int >( std::min_element( std::begin( distances ), std::end( distances ) ) - std::begin( distances ) );
            }

            if( ImGui::IsItemActive() && a_viewer.m_dragging == 2 )
            {
                // The midtone is a fraction of the way from black to white: black and white keep their levels.
                const float span = float( a_viewer.m_white - a_viewer.m_black );
                a_viewer.m_midtone = std::clamp( ( float( level ) - float( a_viewer.m_black ) ) / span, 0.001f, 0.999f );
            }
            else if( ImGui::IsItemActive() && a_viewer.m_dragging >= 0 )
            {
                a_viewer.m_manualStretch = true;
                if( a_viewer.m_dragging == 0 )
                {
                    a_viewer.m_black = std::min( level, a_viewer.m_white - 1 );
                }
                else
                {
                    a_viewer.m_white = std::max( level, a_viewer.m_black + 1 );
                }
            }

            if( ImGui::IsItemHovered() || ImGui::IsItemActive() )
            {
                ImGui::SetMouseCursor( ImGuiMouseCursor_ResizeEW );
            }
        }

        if( !ImGui::IsItemActive() )
        {
            a_viewer.m_dragging = -1;
        }

        ImDrawList* draw = ImGui::GetWindowDrawList();
        draw->AddRectFilled( min, max, IM_COL32( 15, 15, 15, 255 ) );
        float highest = 1.0f;
        for( const auto& bins : levels.m_bins )
        {
            highest = std::max( highest, *std::max_element( bins.begin(), bins.end() ) );
        }

        const bool logarithmic = a_viewer.m_histogramLog;
        const float top = logarithmic ? std::log1p( highest ) : highest;
        const ImU32 grey = IM_COL32( 230, 230, 230, 230 );
        const ImU32 colours[] = { IM_COL32( 255, 90, 90, 220 ), IM_COL32( 90, 230, 90, 220 ), IM_COL32( 110, 140, 255, 220 ) };
        ImVec2 points[ Levels::sm_bins ];
        for( size_t h = 0; h < levels.m_bins.size(); h++ )
        {
            for( int i = 0; i < Levels::sm_bins; i++ )
            {
                points[ i ] = ImVec2( min.x + ( i + 0.5f ) * size.x / Levels::sm_bins,
                                      max.y - ( logarithmic ? std::log1p( levels.m_bins[ h ][ i ] ) : levels.m_bins[ h ][ i ] ) / top * ( size.y - 2.0f ) );
            }

            draw->AddPolyline( points, Levels::sm_bins, levels.m_bins.size() == 1 ? grey : colours[ h ], ImDrawFlags_None, a_scale );
        }

        const auto marker = [ & ]( uint32_t a_value, ImU32 a_colour )
        {
            if( a_value < levels.m_top )
            {
                const float x = min.x + float( a_value ) / float( levels.m_top ) * size.x;
                draw->AddLine( ImVec2( x, min.y ), ImVec2( x, max.y ), a_colour, a_scale );
            }
        };

        // The stretch's lines, while dragged where the mouse put them, with handles to grab; its curve from black
        // (bottom) to white (top), and the midtone's handle where the curve is half way up.
        if( a_stretch && a_image.m_white > 0 )
        {
            const bool manual = a_viewer.m_manualStretch;
            const uint32_t black = manual ? a_viewer.m_black : a_image.m_black;
            const uint32_t white = manual ? a_viewer.m_white : a_image.m_white;
            const ImU32 curveColour = IM_COL32( 255, 205, 70, 200 );
            const float left = xOf( black );
            const float right = xOf( white );
            std::vector< ImVec2 > curve;
            curve.emplace_back( min.x, max.y - 1.0f );
            curve.emplace_back( left, max.y - 1.0f );
            const int steps = std::max( 2, static_cast< int >( ( right - left ) / a_scale ) );
            for( int k = 1; k <= steps; k++ )
            {
                const float t = float( k ) / float( steps );
                curve.emplace_back( left + t * ( right - left ), max.y - 1.0f - midtoneTransfer( a_viewer.m_midtone, t ) * ( size.y - 2.0f ) );
            }

            curve.emplace_back( max.x, min.y + 1.0f );
            draw->AddPolyline( curve.data(), static_cast< int >( curve.size() ), curveColour, ImDrawFlags_None, a_scale );
            for( const uint32_t value : { black, white } )
            {
                const ImU32 colour = IM_COL32( 220, 220, 220, 230 );
                marker( std::min( value, levels.m_top - 1 ), colour );
                const float x = xOf( value );
                draw->AddTriangleFilled( ImVec2( x - 4 * a_scale, min.y ), ImVec2( x + 4 * a_scale, min.y ), ImVec2( x, min.y + 6 * a_scale ), colour );
            }

            const float mid = left + a_viewer.m_midtone * ( right - left );
            draw->AddLine( ImVec2( mid, min.y ), ImVec2( mid, max.y ), IM_COL32( 255, 205, 70, 90 ), a_scale );
            draw->AddTriangleFilled( ImVec2( mid - 4 * a_scale, max.y ), ImVec2( mid + 4 * a_scale, max.y ), ImVec2( mid, max.y - 6 * a_scale ), curveColour );
        }

        marker( levels.m_clip, IM_COL32( 255, 60, 60, 230 ) );
        draw->AddRect( min, max, IM_COL32( 90, 90, 90, 255 ) );
    }

    // Green for the best of a set of values (a_value at a_best), to red for the worst (at a_worst).
    ImU32 rating( double a_value, double a_best, double a_worst )
    {
        const float t = a_worst > a_best ? static_cast< float >( std::clamp( ( a_value - a_best ) / ( a_worst - a_best ), 0.0, 1.0 ) ) : 0.0f;
        return IM_COL32( static_cast< int >( 90 + t * 165 ), static_cast< int >( 230 - t * 140 ), static_cast< int >( 120 - t * 50 ), 255 );
    }

    // A Bahtinov offset within this many of the image's pixels counts as in focus.
    constexpr double sm_bahtinovFocused = 0.3;

    // The Bahtinov offset as a number, and as a mark on a scale from -4 to 4 pixels (in focus at 0).
    void drawBahtinov( const ViewFrame& a_frame, const Viewer& a_viewer, float a_scale )
    {
        const int measured = a_viewer.measuredImage( a_frame.m_images.size() );
        const RegionStats* region = measured >= 0 && measured < int( a_frame.m_images.size() ) && a_frame.m_images[ measured ].m_region.m_valid
                                        ? &a_frame.m_images[ measured ].m_region
                                        : nullptr;
        if( !region )
        {
            ImGui::TextDisabled( "Measuring..." );
            return;
        }

        const BahtinovStats& bahtinov = region->m_bahtinov;
        if( !bahtinov.m_found )
        {
            ImGui::TextDisabled( "No mask spikes found" );
            if( a_viewer.m_selectionImage < 0 )
            {
                ImGui::TextDisabled( "Shift+drag around the star: faster, surer" );
            }

            return;
        }

        const bool focused = std::abs( bahtinov.m_offset ) < sm_bahtinovFocused;
        ImGui::Text( "Offset %+.2f px", bahtinov.m_offset );
        ImGui::SameLine();
        ImGui::TextColored( focused ? ImVec4( 0.35f, 0.9f, 0.45f, 1.0f ) : ImVec4( 1.0f, 0.65f, 0.25f, 1.0f ), focused ? "in focus" : "" );
        constexpr float sm_range = 4.0f;
        const ImVec2 size( ImGui::GetContentRegionAvail().x, 14.0f * a_scale );
        const ImVec2 min = ImGui::GetCursorScreenPos();
        const ImVec2 max( min.x + size.x, min.y + size.y );
        ImGui::Dummy( size );
        ImDrawList* draw = ImGui::GetWindowDrawList();
        const float middle = ( min.x + max.x ) / 2;
        const float perPixel = size.x / ( 2 * sm_range );
        draw->AddRectFilled( min, max, IM_COL32( 15, 15, 15, 255 ) );
        draw->AddRectFilled( ImVec2( middle - float( sm_bahtinovFocused ) * perPixel, min.y ), ImVec2( middle + float( sm_bahtinovFocused ) * perPixel, max.y ),
                             IM_COL32( 40, 110, 55, 255 ) );
        for( int pixel = -3; pixel <= 3; pixel++ )
        {
            const float x = middle + pixel * perPixel;
            draw->AddLine( ImVec2( x, pixel == 0 ? min.y : max.y - 4 * a_scale ), ImVec2( x, max.y ), IM_COL32( 120, 120, 120, 255 ), a_scale );
        }

        const float x = middle + std::clamp( float( bahtinov.m_offset ), -sm_range, sm_range ) * perPixel;
        draw->AddTriangleFilled( ImVec2( x - 5 * a_scale, min.y ), ImVec2( x + 5 * a_scale, min.y ), ImVec2( x, max.y ),
                                 focused ? IM_COL32( 90, 230, 120, 255 ) : IM_COL32( 255, 170, 60, 255 ) );
        draw->AddRect( min, max, IM_COL32( 90, 90, 90, 255 ) );
    }

    // The field measurement of the image shown: a 3x3 table of the tiles' HFR, tilt and curvature.
    void drawField( const ViewFrame& a_frame, const Viewer& a_viewer )
    {
        const int shown = a_viewer.shownImage( a_frame.m_images.size() );
        const FieldStats* field = shown < int( a_frame.m_images.size() ) && a_frame.m_images[ shown ].m_field.m_valid ? &a_frame.m_images[ shown ].m_field : nullptr;
        if( !field )
        {
            ImGui::TextDisabled( "Measuring..." );
            return;
        }

        if( field->m_total == 0 )
        {
            ImGui::TextDisabled( "No stars found" );
            return;
        }

        double best = 1e9;
        double worst = 0;
        for( const double hfr : field->m_hfr )
        {
            if( hfr > 0 )
            {
                best = std::min( best, hfr );
                worst = std::max( worst, hfr );
            }
        }

        if( ImGui::BeginTable( "field", FieldStats::sm_tiles, ImGuiTableFlags_Borders | ImGuiTableFlags_SizingStretchSame ) )
        {
            for( int t = 0; t < FieldStats::sm_tiles * FieldStats::sm_tiles; t++ )
            {
                ImGui::TableNextColumn();
                if( field->m_hfr[ t ] > 0 )
                {
                    ImGui::PushStyleColor( ImGuiCol_Text, rating( field->m_hfr[ t ], best, worst ) );
                    ImGui::Text( "%.2f", field->m_hfr[ t ] );
                    ImGui::PopStyleColor();
                }
                else
                {
                    ImGui::TextDisabled( "-" );
                }

                ImGui::SetItemTooltip( "%d stars", field->m_stars[ t ] );
            }

            ImGui::EndTable();
        }

        if( field->m_corners )
        {
            ImGui::Text( "Tilt %.0f %%   Curvature %+.0f %%", field->m_tilt, field->m_curvature );
            ImGui::SetItemTooltip( "Median HFR (px) per ninth of the image.\nTilt: how far the corners differ, relative to their mean.\nCurvature: the corners' mean relative to the centre (+: corners softer)" );
        }
        else
        {
            ImGui::TextDisabled( "Too few stars in the corners" );
        }

        ImGui::TextDisabled( "%d stars, every second (%.0f ms)", field->m_total, field->m_ms );
    }

    // The camera's values for a FITS or SER file (when the camera writing the stream is the one selected), and the
    // image's own.
    CaptureInfo captureInfo( const CameraControl& a_camera, const FrameSource& a_source, const ViewImage* a_image )
    {
        CaptureInfo info;
        if( a_image )
        {
            info.m_tvSec = a_image->m_tvSec;
            info.m_tvUsec = a_image->m_tvUsec;
            info.m_frameNumber = a_image->m_frameNumber;
            // The region the frame says it was taken of, when its stream tells (binning 0: it does not).
            if( a_image->m_binning > 0 )
            {
                info.m_binning = static_cast< int >( a_image->m_binning );
                info.m_offsetX = static_cast< int >( a_image->m_offsetX );
                info.m_offsetY = static_cast< int >( a_image->m_offsetY );
            }
        }

        const camera_msgs::CameraEntry* camera = a_camera.camera();
        if( !camera || camera->stream_name() != a_source.name() )
        {
            return info;
        }

        info.m_instrument = camera->model().empty() ? camera->name() : camera->model();
        // The first of these features the camera has, as a number, with its unit.
        const auto value = [ & ]( std::initializer_list< const char* > a_names, double& a_value, std::string* a_unit = nullptr )
        {
            for( const char* name : a_names )
            {
                for( const camera_msgs::Feature& feature : a_camera.features() )
                {
                    if( feature.name() != name || ( feature.type() != camera_msgs::INTEGER && feature.type() != camera_msgs::FLOAT ) )
                    {
                        continue;
                    }

                    a_value = feature.type() == camera_msgs::FLOAT ? feature.float_value() : double( feature.int_value() );
                    if( a_unit )
                    {
                        *a_unit = feature.unit();
                    }

                    return true;
                }
            }

            return false;
        };

        double number = 0;
        std::string unit;
        if( value( { "ExposureTime", "Exposure" }, number, &unit ) )
        {
            info.m_exposureSeconds = number * ( unit == "s" ? 1.0 : unit == "ms" ? 1e-3
                                                                                 : 1e-6 );
        }

        if( value( { "Gain" }, number ) )
        {
            info.m_gain = number;
        }

        if( value( { "Offset", "BlackLevel" }, number ) )
        {
            info.m_offset = number;
        }

        if( value( { "Temperature", "DeviceTemperature", "SensorTemperature" }, number ) )
        {
            info.m_temperature = number;
        }

        if( info.m_binning == 0 && value( { "Binning", "BinningHorizontal" }, number ) )
        {
            info.m_binning = static_cast< int >( number );
        }

        return info;
    }

    // The images shown: both when both are, else the one.
    std::vector< int > shownImages( const Viewer& a_viewer, const ViewFrame& a_frame )
    {
        if( a_frame.m_images.empty() )
        {
            return {};
        }

        if( a_viewer.m_view == View::Both && a_frame.m_images.size() > 1 )
        {
            return { 0, 1 };
        }

        return { a_viewer.shownImage( a_frame.m_images.size() ) };
    }

    // Writes a copy of a_image (BGR when in colour) to a FITS file in the background.
    void saveFits( Capture& a_capture, const std::string& a_path, const cv::Mat& a_image, uint32_t a_fourcc, const CaptureInfo& a_info )
    {
        cv::Mat copy;
        if( a_image.channels() == 4 )
        {
            cv::cvtColor( a_image, copy, cv::COLOR_BGRA2BGR );
        }
        else if( a_image.channels() == 3 && a_fourcc == V4L2_PIX_FMT_RGB24 )
        {
            cv::cvtColor( a_image, copy, cv::COLOR_RGB2BGR );
        }
        else
        {
            copy = a_image.clone();
        }

        a_capture.m_saves.add( [ a_path, copy, a_fourcc, a_info ]
        {
            const std::string error = writeFits( a_path, copy, a_fourcc, a_info );
            return error.empty() ? "Saved " + std::filesystem::path( a_path ).filename().string() : "Not saved: " + error;
        } );
    }

    // The images shown, as they came from the camera (without the dark frame), or the stack while it is shown.
    void saveShown( const FrameSource& a_source, const Viewer& a_viewer, const ViewFrame& a_frame, const CameraControl& a_camera, Capture& a_capture )
    {
        const std::vector< int > images = shownImages( a_viewer, a_frame );
        for( const int index : images )
        {
            const ViewImage& image = a_frame.m_images[ index ];
            const bool stack = image.m_stacked > 0;
            const cv::Mat& data = stack || image.m_original.empty() ? image.m_raw : image.m_original;
            if( data.empty() )
            {
                continue;
            }

            CaptureInfo info = captureInfo( a_camera, a_source, &image );
            info.m_stacked = image.m_stacked;
            info.m_darkSubtracted = stack && image.m_darkSubtracted;
            std::string drizzled;
            if( stack && image.m_drizzle > 1 )
            {
                // Not in the camera's pixels: its binning and place on the sensor would mislead.
                info.m_drizzle = image.m_drizzle;
                info.m_binning = 0;
                info.m_offsetX = info.m_offsetY = -1;
                char text[ 32 ];
                std::snprintf( text, sizeof( text ), "_drizzle%gx", image.m_drizzle );
                drizzled = text;
            }

            const std::string suffix = ( images.size() > 1 ? "_" + std::to_string( index ) : std::string() ) +
                                       ( stack ? "_stack" + std::to_string( image.m_stacked ) : std::string() ) + drizzled + ".fits";
            saveFits( a_capture, captureFolder() + "/" + captureName( a_source.name(), suffix ), data, image.m_fourcc, info );
        }
    }

    void saveDark( const FrameSource& a_source, const Viewer& a_viewer, const ViewFrame& a_frame, const CameraControl& a_camera, Capture& a_capture )
    {
        const std::vector< int > images = shownImages( a_viewer, a_frame );
        for( const int index : images )
        {
            cv::Mat dark;
            uint32_t fourcc = 0;
            cv::Point offset;
            uint32_t binning = 0;
            if( !a_source.darkFrame( index, dark, fourcc, &offset, &binning ) )
            {
                continue;
            }

            CaptureInfo info = captureInfo( a_camera, a_source, nullptr );
            info.m_imageType = "Dark";
            if( binning > 0 )
            {
                info.m_binning = static_cast< int >( binning );
                info.m_offsetX = offset.x;
                info.m_offsetY = offset.y;
            }

            info.m_stacked = a_source.darkStatus().m_frames;
            const std::string suffix = ( images.size() > 1 ? "_" + std::to_string( index ) : std::string() ) + "_dark.fits";
            saveFits( a_capture, captureFolder() + "/" + captureName( a_source.name(), suffix ), dark, fourcc, info );
        }
    }

    void toggleRecording( const FrameSource& a_source, const Viewer& a_viewer, const ViewFrame& a_frame, const CameraControl& a_camera,
                          Capture& a_capture )
    {
        Recorder& recorder = a_capture.m_recorder;
        if( recorder.recording() )
        {
            recorder.requestStop();
            return;
        }

        const int index = a_viewer.shownImage( a_frame.m_images.size() );
        const std::string suffix = index > 0 ? "_" + std::to_string( index ) + ".ser" : std::string( ".ser" );
        recorder.start( a_source.name(), index, captureFolder() + "/" + captureName( a_source.name(), suffix ), captureInfo( a_camera, a_source, nullptr ) );
    }

    void setStacking( FrameSource& a_source, bool a_on )
    {
        if( a_on && !a_source.m_stacking )
        {
            a_source.stacker().reset();
        }

        a_source.m_stacking = a_on;
    }

    void handleKeys( GLFWwindow* a_window, FrameSource& a_source, Viewer& a_viewer, const ViewFrame& a_frame, const CameraControl& a_camera,
                     Capture& a_capture )
    {
        if( ImGui::GetIO().WantTextInput )
        {
            return;
        }

        // The keys of the earlier viewer.
        const std::pair< ImGuiKey, Colour > colours[] = {
            { ImGuiKey_1, Colour::EdgeAware }, { ImGuiKey_2, Colour::Vng }, { ImGuiKey_3, Colour::Grey }, { ImGuiKey_4, Colour::Raw } };
        for( const auto& [ key, colour ] : colours )
        {
            if( ImGui::IsKeyPressed( key, false ) )
            {
                a_source.m_colour = colour;
            }
        }

        const std::pair< ImGuiKey, View > views[] = {
            { ImGuiKey_5, View::Both }, { ImGuiKey_6, View::Left }, { ImGuiKey_7, View::Right } };
        for( const auto& [ key, view ] : views )
        {
            if( ImGui::IsKeyPressed( key, false ) )
            {
                a_viewer.m_view = view;
            }
        }

        if( ImGui::IsKeyPressed( ImGuiKey_F, false ) )
        {
            a_viewer.m_fit = !a_viewer.m_fit;
            if( !a_viewer.m_fit )
            {
                a_viewer.m_zoom = 1.0f;
            }
        }

        // The stretch is set in the histogram: it needs it shown.
        if( ImGui::IsKeyPressed( ImGuiKey_S, false ) )
        {
            a_source.m_stretch = !a_source.m_stretch;
            a_viewer.m_histogram = a_viewer.m_histogram || a_source.m_stretch;
        }

        if( ImGui::IsKeyPressed( ImGuiKey_H, false ) )
        {
            a_viewer.m_histogram = !a_viewer.m_histogram;
            a_source.m_stretch = a_source.m_stretch && a_viewer.m_histogram;
        }

        if( ImGui::IsKeyPressed( ImGuiKey_W, false ) )
        {
            a_viewer.m_highlightClipped = !a_viewer.m_highlightClipped;
        }

        if( ImGui::IsKeyPressed( ImGuiKey_L, false ) )
        {
            a_viewer.m_loupe = !a_viewer.m_loupe;
        }

        if( ImGui::IsKeyPressed( ImGuiKey_B, false ) )
        {
            a_viewer.m_bahtinov = !a_viewer.m_bahtinov;
        }

        if( ImGui::IsKeyPressed( ImGuiKey_T, false ) )
        {
            a_viewer.m_field = !a_viewer.m_field;
        }

        if( ImGui::IsKeyPressed( ImGuiKey_X, false ) )
        {
            a_viewer.m_crosshair = !a_viewer.m_crosshair;
        }

        // Off, horizontal, vertical, their 2x2 blocks, off again.
        if( ImGui::IsKeyPressed( ImGuiKey_G, false ) )
        {
            a_viewer.m_profile = ( a_viewer.m_profile + 1 ) % 5;
        }

        if( ImGui::IsKeyPressed( ImGuiKey_Escape, false ) )
        {
            a_viewer.clearSelection();
            a_viewer.clearMeasure();
        }

        if( ImGui::IsKeyPressed( ImGuiKey_P, false ) )
        {
            saveShown( a_source, a_viewer, a_frame, a_camera, a_capture );
        }

        if( ImGui::IsKeyPressed( ImGuiKey_R, false ) )
        {
            toggleRecording( a_source, a_viewer, a_frame, a_camera, a_capture );
        }

        if( ImGui::IsKeyPressed( ImGuiKey_D, false ) )
        {
            a_source.m_subtractDark = !a_source.m_subtractDark;
        }

        if( ImGui::IsKeyPressed( ImGuiKey_K, false ) )
        {
            setStacking( a_source, !a_source.m_stacking );
        }

        if( ImGui::IsKeyPressed( ImGuiKey_C, false ) )
        {
            a_viewer.m_showCamera = !a_viewer.m_showCamera;
        }

        if( ImGui::IsKeyPressed( ImGuiKey_Space, false ) )
        {
            a_viewer.m_paused = !a_viewer.m_paused;
        }

        if( ImGui::IsKeyPressed( ImGuiKey_Q, false ) )
        {
            glfwSetWindowShouldClose( a_window, GLFW_TRUE );
        }
    }

    void drawPanel( FrameSource& a_source, Viewer& a_viewer, const ViewFrame& a_frame, std::string& a_streamName,
                    CameraControl& a_camera, Capture& a_capture, float a_scale )
    {
        ImGui::SeparatorText( "Stream" );
        ImGui::SetNextItemWidth( -FLT_MIN );
        if( ImGui::InputText( "##stream", &a_streamName, ImGuiInputTextFlags_EnterReturnsTrue ) )
        {
            a_source.setName( a_streamName );
            // The settings follow when a camera of SensorInterface writes this stream.
            a_camera.selectStream( a_streamName );
        }

        ImGui::SetItemTooltip( "Name of the stream, e.g. ASI_0; Enter to open it" );
        switch( a_source.state() )
        {
            case FrameSource::State::WaitingForStream:
                ImGui::TextColored( ImVec4( 1.0f, 0.7f, 0.3f, 1.0f ), "Waiting for the stream..." );
                break;
            case FrameSource::State::WaitingForFrames:
                ImGui::TextColored( ImVec4( 1.0f, 0.85f, 0.4f, 1.0f ), "Waiting for frames..." );
                break;
            case FrameSource::State::Streaming:
                ImGui::TextColored( ImVec4( 0.5f, 1.0f, 0.5f, 1.0f ), "Streaming, %.1f fps", a_source.inputFps() );
                break;
        }

        const std::string problem = a_source.problem();
        if( !problem.empty() )
        {
            ImGui::TextColored( ImVec4( 1.0f, 0.4f, 0.4f, 1.0f ), "%s", problem.c_str() );
        }

        ImGui::SeparatorText( "Frame" );
        if( a_frame.m_images.empty() )
        {
            ImGui::TextDisabled( "none yet" );
        }

        for( size_t i = 0; i < a_frame.m_images.size(); i++ )
        {
            const ViewImage& image = a_frame.m_images[ i ];
            ImGui::Text( "%s%d x %d, %s, %u bit", a_frame.m_images.size() > 1 ? ( i == 0 ? "Left: " : "Right: " ) : "",
                         image.m_pixels.cols, image.m_pixels.rows, fourccText( image.m_fourcc ).c_str(), image.m_bpp );
        }

        if( !a_frame.m_images.empty() )
        {
            const ViewImage& image = a_frame.m_images[ 0 ];
            ImGui::Text( "Frame %u (sequence %llu)", image.m_frameNumber, static_cast< unsigned long long >( a_frame.m_sequence ) );
            ImGui::Text( "Converted in %.1f ms", a_frame.m_convertMs );
            ImGui::Text( "Skipped %llu frames", static_cast< unsigned long long >( a_source.skippedFrames() ) );
            ImGui::SetItemTooltip( "Frames that came while the previous one was converted" );
        }

        ImGui::Text( "Display %.0f fps", ImGui::GetIO().Framerate );

        ImGui::SeparatorText( "Colour" );
        static const char* const colourNames[] = { "Bilinear (fast)", "Edge aware", "Malvar-He-Cutler", "VNG", "GBTF", "RI (slow)", "MLRI (slow)", "Grey", "Raw" };
        int colour = static_cast< int >( a_source.m_colour.load() );
        ImGui::SetNextItemWidth( -FLT_MIN );
        if( ImGui::Combo( "##colour", &colour, colourNames, IM_ARRAYSIZE( colourNames ) ) )
        {
            a_source.m_colour = static_cast< Colour >( colour );
        }

        ImGui::SetItemTooltip( "How colour (Bayer) images are shown; mono images are always grey.\n"
                               "Malvar-He-Cutler: about as fast as bilinear, sharper, and keeps each colour's light (the best of\n"
                               "these for star colours).\n"
                               "VNG: dcraw's variable number of gradients; holds up best in heavy noise.\n"
                               "GBTF: sharp on photographs, but more false colour on McMaster-like strong colours.\n"
                               "RI, MLRI: residual interpolation, the sharpest and least false colour around small stars;\n"
                               "about 0.3 s for a full 26 MP frame, so best with a smaller ROI.\n"
                               "Keys: 1 edge aware, 2 VNG, 3 grey, 4 raw" );
        ImGui::TextUnformatted( "False colour" );
        ImGui::SameLine();
        int palette = a_source.m_palette;
        ImGui::SetNextItemWidth( -FLT_MIN );
        if( ImGui::Combo( "##palette", &palette, FrameSource::sm_palettes, IM_ARRAYSIZE( FrameSource::sm_palettes ) ) )
        {
            a_source.m_palette = palette;
        }

        ImGui::SetItemTooltip( "The brightness through a palette, so small differences stand out.\nSaturated pixels are then shown in magenta" );
        // The levels of the image shown (the left one when both are).
        const int levelsImage = a_viewer.m_view == View::Right && a_frame.m_images.size() > 1 ? 1 : 0;
        ImGui::SeparatorText( "Levels" );
        if( ImGui::Checkbox( "Histogram (H)", &a_viewer.m_histogram ) && !a_viewer.m_histogram )
        {
            a_source.m_stretch = false;
        }

        ImGui::SetItemTooltip( "Of the image as it came from the camera.\nGrey lines: the stretch's black and white; yellow: its curve and midtone (drag any of them);\nred: the saturation level" );
        ImGui::SameLine();
        ImGui::Checkbox( "Log", &a_viewer.m_histogramLog );
        ImGui::SetItemTooltip( "Log scale: shows the few pixels of stars and the faint tail too.\nOff: linear, the counts as they are" );
        bool stretch = a_source.m_stretch;
        if( ImGui::Checkbox( "Stretch (S)", &stretch ) )
        {
            a_source.m_stretch = stretch;
            a_viewer.m_histogram = a_viewer.m_histogram || stretch;
        }

        ImGui::SetItemTooltip( "Shows the levels between the black and white lines of the histogram as black to white.\nAutomatic: the darkest 0.1 %% to the brightest 0.1 %%; drag a line to set it yourself" );
        if( stretch && levelsImage < int( a_frame.m_images.size() ) && a_frame.m_images[ levelsImage ].m_white > 0 )
        {
            ImGui::SameLine();
            ImGui::TextDisabled( "%u - %u", a_frame.m_images[ levelsImage ].m_black, a_frame.m_images[ levelsImage ].m_white );
            ImGui::SameLine();
            if( a_viewer.m_manualStretch )
            {
                if( ImGui::SmallButton( "Auto" ) )
                {
                    a_viewer.m_manualStretch = false;
                }

                ImGui::SetItemTooltip( "Back to the automatic levels" );
            }
            else
            {
                ImGui::TextDisabled( "(auto)" );
            }

            ImGui::SetNextItemWidth( 120.0f * a_scale );
            ImGui::SliderFloat( "Midtone", &a_viewer.m_midtone, 0.001f, 0.999f, "%.3f", ImGuiSliderFlags_Logarithmic | ImGuiSliderFlags_AlwaysClamp );
            ImGui::SetItemTooltip( "Where between black and white the stretch shows mid grey (the yellow marker).\n0.5: linear; lower brightens the faint levels, higher darkens them.\nCtrl+click to type a value" );
            if( a_viewer.m_midtone != 0.5f )
            {
                ImGui::SameLine();
                if( ImGui::SmallButton( "Linear" ) )
                {
                    a_viewer.m_midtone = 0.5f;
                }

                ImGui::SetItemTooltip( "A straight line from black to white again" );
            }
        }

        const Levels* levels = levelsImage < int( a_frame.m_images.size() ) && a_frame.m_images[ levelsImage ].m_levels.m_valid
                                   ? &a_frame.m_images[ levelsImage ].m_levels
                                   : nullptr;
        if( a_viewer.m_histogram && levels )
        {
            const ViewImage& image = a_frame.m_images[ levelsImage ];
            drawHistogram( image, a_viewer, a_source.m_stretch, a_scale );
            ImGui::TextDisabled( "0 - %u", levels->m_top - 1 );
            if( levels->m_mean.size() == 1 )
            {
                ImGui::Text( "Mean %.0f", levels->m_mean[ 0 ] );
            }
            else if( levels->m_mean.size() == 3 )
            {
                ImGui::Text( "Mean R %.0f  G %.0f  B %.0f", levels->m_mean[ 0 ], levels->m_mean[ 1 ], levels->m_mean[ 2 ] );
            }
        }

        ImGui::Checkbox( "Saturated pixels (W)", &a_viewer.m_highlightClipped );
        ImGui::SetItemTooltip( "Shows saturated pixels in red: those at the saturation level or above.\nAutomatic: the camera's white level (its bits, shifted to 16 bits or not), else the highest value the image's bits hold" );
        if( ImGui::Checkbox( "Custom level", &a_viewer.m_customSaturation ) && a_viewer.m_customSaturation && levels )
        {
            // Starts from the automatic level.
            a_viewer.m_saturationLevel = static_cast< int >( levels->m_clip );
        }

        ImGui::SetItemTooltip( "Your own saturation level, e.g. when the camera's gamma or processing uses every bit.\nIt also sets the histogram's red line and the focus peak's warning" );
        if( a_viewer.m_customSaturation )
        {
            ImGui::SameLine();
            ImGui::SetNextItemWidth( -FLT_MIN );
            ImGui::InputInt( "##saturation", &a_viewer.m_saturationLevel, 1, 16 );
            a_viewer.m_saturationLevel = std::clamp( a_viewer.m_saturationLevel, 1, 65535 );
        }

        if( levels )
        {
            ImGui::TextDisabled( "%.2f %% saturated (at %u or more%s)", levels->m_clippedPercent, levels->m_clip,
                                 a_viewer.m_customSaturation ? "" : ", auto" );
        }

        ImGui::SeparatorText( "Pixel" );
        const int hover = a_viewer.m_hoverImage;
        if( hover >= 0 && hover < int( a_frame.m_images.size() ) && a_viewer.m_hoverX < a_frame.m_images[ hover ].m_raw.cols &&
            a_viewer.m_hoverY < a_frame.m_images[ hover ].m_raw.rows )
        {
            ImGui::Text( "X %d, Y %d: %s", a_viewer.m_hoverX, a_viewer.m_hoverY,
                         pixelText( a_frame.m_images[ hover ], a_viewer.m_hoverX, a_viewer.m_hoverY ).c_str() );
        }
        else
        {
            ImGui::TextDisabled( "Point at the image for its value" );
        }

        ImGui::SeparatorText( "Selection" );
        // Camera regions go to the camera writing this stream.
        const bool cameraOfStream = a_camera.camera() && a_camera.camera()->stream_name() == a_source.name();
        const int selected = a_viewer.m_selectionImage;
        const RegionStats* region =
            selected >= 0 && selected < int( a_frame.m_images.size() ) && a_frame.m_images[ selected ].m_region.m_valid
                ? &a_frame.m_images[ selected ].m_region
                : nullptr;
        if( selected < 0 )
        {
            ImGui::TextDisabled( "Shift+drag on the image to select" );
        }
        else
        {
            ImGui::Text( "%d x %d at %d, %d", a_viewer.m_selection.width, a_viewer.m_selection.height, a_viewer.m_selection.x,
                         a_viewer.m_selection.y );
            ImGui::SameLine();
            if( ImGui::SmallButton( "Clear" ) )
            {
                a_viewer.clearSelection();
            }

            ImGui::SetItemTooltip( "Esc" );
        }

        ImGui::BeginDisabled( !cameraOfStream || selected < 0 || a_viewer.m_selecting );
        if( ImGui::Button( "Set camera ROI" ) && setCameraRegion( a_camera, a_viewer.m_selection ) )
        {
            // The camera then sends only the selection: it no longer applies.
            a_viewer.clearSelection();
        }

        ImGui::EndDisabled();
        if( ImGui::IsItemHovered( ImGuiHoveredFlags_AllowWhenDisabled ) )
        {
            ImGui::SetTooltip( "The camera sends only the selected region (faster), rounded to the steps it allows" );
        }

        ImGui::SameLine();
        ImGui::BeginDisabled( !cameraOfStream );
        if( ImGui::Button( "Full frame" ) && setFullFrame( a_camera ) )
        {
            a_viewer.clearSelection();
        }

        ImGui::EndDisabled();
        if( ImGui::IsItemHovered( ImGuiHoveredFlags_AllowWhenDisabled ) )
        {
            ImGui::SetTooltip( "The camera sends its whole sensor again" );
        }

        if( region && ImGui::BeginTable( "stats", 6, ImGuiTableFlags_SizingStretchProp | ImGuiTableFlags_RowBg ) )
        {
            for( const char* heading : { "", "Mean", "Median", "Std", "Min", "Max" } )
            {
                ImGui::TableSetupColumn( heading );
            }

            ImGui::TableHeadersRow();
            static const char* const sm_colours[] = { "R", "G", "B" };
            for( size_t c = 0; c < region->m_channels.size(); c++ )
            {
                const ChannelStats& stats = region->m_channels[ c ];
                ImGui::TableNextRow();
                ImGui::TableNextColumn();
                ImGui::TextUnformatted( region->m_channels.size() == 1 ? "" : sm_colours[ c ] );
                ImGui::TableNextColumn();
                ImGui::Text( "%.1f", stats.m_mean );
                ImGui::TableNextColumn();
                ImGui::Text( "%.0f", stats.m_median );
                ImGui::TableNextColumn();
                ImGui::Text( "%.1f", stats.m_stdDev );
                ImGui::TableNextColumn();
                ImGui::Text( "%u", stats.m_min );
                ImGui::TableNextColumn();
                ImGui::Text( "%u", stats.m_max );
            }

            ImGui::EndTable();
        }

        if( a_camera.camera() )
        {
            drawRoiMap( a_camera, a_viewer, cameraOfStream, a_scale );
        }

        ImGui::SeparatorText( "Focus" );
        if( ImGui::Checkbox( "Focus values", &a_viewer.m_focus ) )
        {
            a_viewer.clearHistory();
        }

        ImGui::SetItemTooltip( "Shows HFR, FWHM, peak and contrast below the image:\nof the selection, or of the whole image without one" );
        ImGui::Checkbox( "Bahtinov mask (B)", &a_viewer.m_bahtinov );
        ImGui::SetItemTooltip( "Finds a Bahtinov mask's three spikes in the selection (or the whole image without one)\nand how far the middle spike is from where the outer two cross: 0 in focus" );
        if( a_viewer.m_bahtinov )
        {
            drawBahtinov( a_frame, a_viewer, a_scale );
        }

        ImGui::Checkbox( "Tilt and curvature (T)", &a_viewer.m_field );
        ImGui::SetItemTooltip( "Measures the stars across the whole image about once a second:\ntheir median HFR in each ninth of it" );
        if( a_viewer.m_field )
        {
            drawField( a_frame, a_viewer );
        }

        ImGui::SeparatorText( "Capture" );
        if( ImGui::Button( "Save FITS (P)" ) )
        {
            saveShown( a_source, a_viewer, a_frame, a_camera, a_capture );
        }

        ImGui::SetItemTooltip( "Saves the image shown as it came from the camera (without the dark frame),\nor the stack while it is shown, to ~/Pictures/Cuttlefish" );
        ImGui::SameLine();
        Recorder& recorder = a_capture.m_recorder;
        const bool recording = recorder.recording();
        if( recording )
        {
            ImGui::PushStyleColor( ImGuiCol_Button, ImVec4( 0.6f, 0.12f, 0.12f, 1.0f ) );
        }

        if( ImGui::Button( recording ? "Stop recording (R)" : "Record SER (R)" ) )
        {
            toggleRecording( a_source, a_viewer, a_frame, a_camera, a_capture );
        }

        if( recording )
        {
            ImGui::PopStyleColor();
        }

        ImGui::SetItemTooltip( "Records every frame of the image shown to a SER video in ~/Pictures/Cuttlefish\n(as it comes from the camera: for planetary stacking)" );
        if( recording )
        {
            const int seconds = static_cast< int >( recorder.seconds() );
            ImGui::TextColored( ImVec4( 1.0f, 0.35f, 0.35f, 1.0f ), recorder.stopping() ? "Finishing" : "REC" );
            ImGui::SameLine();
            ImGui::Text( "%02d:%02d  %llu frames  %.1f fps", seconds / 60, seconds % 60, static_cast< unsigned long long >( recorder.framesWritten() ),
                         recorder.seconds() > 0 ? recorder.framesWritten() / recorder.seconds() : 0.0 );
            ImGui::TextDisabled( "%.2f GB written, %.0f %% waiting in memory", recorder.bytesWritten() / 1e9, recorder.backlog() * 100 );
        }
        else if( !recorder.error().empty() )
        {
            ImGui::TextColored( ImVec4( 1.0f, 0.65f, 0.25f, 1.0f ), "%s", recorder.error().c_str() );
        }
        else if( recorder.framesWritten() > 0 )
        {
            ImGui::TextDisabled( "Recorded %llu frames: %s", static_cast< unsigned long long >( recorder.framesWritten() ),
                                 std::filesystem::path( recorder.path() ).filename().c_str() );
        }

        if( recorder.framesDropped() > 0 || recorder.framesMissed() > 0 )
        {
            ImGui::TextColored( ImVec4( 1.0f, 0.65f, 0.25f, 1.0f ), "%llu dropped (disk too slow), %llu missed", static_cast< unsigned long long >( recorder.framesDropped() ),
                                static_cast< unsigned long long >( recorder.framesMissed() ) );
        }

        const std::string saved = a_capture.m_saves.status();
        if( !saved.empty() )
        {
            ImGui::TextDisabled( "%s", saved.c_str() );
        }

        ImGui::SeparatorText( "Dark frame" );
        const FrameSource::DarkStatus dark = a_source.darkStatus();
        if( dark.m_wanted > 0 )
        {
            char progress[ 48 ];
            std::snprintf( progress, sizeof( progress ), "Taking dark %d/%d", dark.m_progress, dark.m_wanted );
            ImGui::ProgressBar( float( dark.m_progress ) / float( dark.m_wanted ), ImVec2( -FLT_MIN, 0.0f ), progress );
        }
        else
        {
            if( ImGui::Button( "Take dark" ) )
            {
                a_source.takeDark( a_capture.m_darkFrames );
            }

            ImGui::SetItemTooltip( "Averages the next frames into a dark frame. Cover the telescope first,\nand keep the exposure, gain and temperature of the frames it is for" );
            ImGui::SameLine();
            // Up to 32767 frames: as many as the 32-bit integer sums hold (32767 x 65535 < 2^31).
            ImGui::SetNextItemWidth( 110.0f * a_scale );
            if( ImGui::InputInt( "frames", &a_capture.m_darkFrames, 10, 100 ) )
            {
                a_capture.m_darkFrames = std::clamp( a_capture.m_darkFrames, 1, 32767 );
            }

            ImGui::SetItemTooltip( "How many frames to average, 1 to 32767. More frames: less noise in the dark frame" );
        }

        if( dark.m_frames > 0 )
        {
            bool subtract = a_source.m_subtractDark;
            if( ImGui::Checkbox( "Subtract dark (D)", &subtract ) )
            {
                a_source.m_subtractDark = subtract;
            }

            ImGui::SetItemTooltip( "Takes the dark frame away from each frame: from what is shown, measured and stacked.\nSaved frames and recordings stay as the camera sent them" );
            ImGui::SameLine();
            if( ImGui::SmallButton( "Save##dark" ) )
            {
                saveDark( a_source, a_viewer, a_frame, a_camera, a_capture );
            }

            ImGui::SameLine();
            if( ImGui::SmallButton( "Clear##dark" ) )
            {
                a_source.clearDark();
                a_source.m_subtractDark = false;
            }

            if( dark.m_binning > 0 )
            {
                ImGui::TextDisabled( "%d frames, %d x %d at %d, %d, bin %u", dark.m_frames, dark.m_size.width, dark.m_size.height, dark.m_offset.x,
                                     dark.m_offset.y, dark.m_binning );
            }
            else
            {
                ImGui::TextDisabled( "%d frames, %d x %d", dark.m_frames, dark.m_size.width, dark.m_size.height );
            }

            ImGui::SetItemTooltip( "The region of the sensor the dark frame was taken of: it is subtracted from any image within it\n"
                                   "(of the same binning and format), so a full frame dark serves every region of interest" );
            if( dark.m_mismatch )
            {
                ImGui::TextColored( ImVec4( 1.0f, 0.65f, 0.25f, 1.0f ), "Image outside the dark's region, or other binning or format:\nnot subtracted" );
            }
        }
        else if( dark.m_wanted == 0 )
        {
            ImGui::TextDisabled( "None taken" );
        }

        ImGui::SeparatorText( "Live stack" );
        bool stacking = a_source.m_stacking;
        if( ImGui::Checkbox( "Stack (K)", &stacking ) )
        {
            setStacking( a_source, stacking );
        }

        ImGui::SetItemTooltip( "Aligns each frame of the image shown to the stack (shift and rotation, following\nsteady drift and field rotation) and averages them; less the dark frame while that is subtracted" );
        if( a_source.m_stacking )
        {
            ImGui::SameLine();
            bool show = a_source.m_showStack;
            if( ImGui::Checkbox( "Show", &show ) )
            {
                a_source.m_showStack = show;
            }

            ImGui::SetItemTooltip( "Shows the stack instead of the frames" );
            ImGui::SameLine();
            if( ImGui::SmallButton( "Restart" ) )
            {
                a_source.stacker().reset();
            }

            // How frames go in: debayered, or merged straight from the camera's pixels onto a grid as fine or finer.
            Stacker& stacker = a_source.stacker();
            static const char* const methodNames[] = { "Debayer", "Raw average", "Drizzle", "Kernel merge", "Wronski merge" };
            const int methods = mergeAvailable( MergeMethod::Wronski ) ? 5 : 4;
            int method = static_cast< int >( stacker.method() );
            static const float scales[] = { 1.0f, 1.5f, 2.0f, 3.0f };
            static const char* const scaleNames[] = { "1x", "1.5x", "2x", "3x" };
            const double scale = stacker.drizzleScale();
            int chosen = 0;
            for( int i = 0; i < 4; i++ )
            {
                if( std::abs( scale - scales[ i ] ) < 1e-6 )
                {
                    chosen = i;
                }
            }

            ImGui::SetNextItemWidth( ImGui::GetFontSize() * 8 );
            if( ImGui::Combo( "##method", &method, methodNames, methods ) )
            {
                stacker.setMethod( static_cast< StackMethod >( method ), scales[ chosen ], stacker.drizzleDrop() );
            }

            ImGui::SetItemTooltip( "How frames go into the stack (a change starts it again):\n"
                                   "Debayer: each frame debayered (bilinear), then added.\n"
                                   "Raw average: the frames simply averaged as they are, not aligned, before debayering;\n"
                                   "the stack is shown (and saved) raw, debayered for the view by the colour method above.\n"
                                   "Over the last frames (a moving average) or all of them.\n"
                                   "The merges put the camera's pixels straight onto the stack, Bayer images without\n"
                                   "debayering, each pixel to its own colour: frames at different sub-pixel places (drift)\n"
                                   "fill in each other's colours, so there is no debayering colour error, and on a finer\n"
                                   "grid detail finer than a pixel (only when stars are 1-2 pixels wide):\n"
                                   "Drizzle: each pixel a small square. Fastest; noisier.\n"
                                   "Kernel merge: each pixel a soft spot, wide where the sky is even, narrow at stars;\n"
                                   "satellites, aircraft and cosmic rays are left out.\n"
                                   "Wronski merge: Wronski et al.'s burst super-resolution (Google; patented, US 12,182,967).\n"
                                   "Sharpest on small stars; keeps more of a satellite trail." );
            if( method == static_cast< int >( StackMethod::Average ) )
            {
                ImGui::SameLine();
                // Applied when the edit ends: each change starts the stack again.
                static int windowEdit = 0;
                static bool windowEditing = false;
                int window = windowEditing ? windowEdit : stacker.window();
                ImGui::SetNextItemWidth( ImGui::GetFontSize() * 6 );
                ImGui::InputInt( "Last", &window, 1, 10 );
                window = std::max( 0, window );
                windowEditing = ImGui::IsItemActive();
                windowEdit = window;
                if( ImGui::IsItemDeactivatedAfterEdit() || ( !windowEditing && window != stacker.window() ) )
                {
                    stacker.setWindow( window );
                }

                ImGui::SetItemTooltip( "Average the last this many frames, each new frame replacing the oldest (a moving\n"
                                       "average); 0: all frames. The frames in it are kept in memory." );
            }

            if( method != static_cast< int >( StackMethod::Debayer ) && method != static_cast< int >( StackMethod::Average ) )
            {
                ImGui::SameLine();
                ImGui::SetNextItemWidth( ImGui::GetFontSize() * 4 );
                if( ImGui::Combo( "##scale", &chosen, scaleNames, 4 ) )
                {
                    stacker.setMethod( static_cast< StackMethod >( method ), scales[ chosen ], stacker.drizzleDrop() );
                }

                ImGui::SetItemTooltip( "The stack's pixels: as the camera's (1x) or finer. Finer helps only when stars are\n"
                                       "about 1-2 pixels wide (undersampled), with many frames; it takes scale^2 more memory." );
            }

            if( method == static_cast< int >( StackMethod::Drizzle ) )
            {
                ImGui::SameLine();
                // Applied when let go: each change starts the stack again. Until then the slider keeps its own value.
                static float dropEdit = 0.7f;
                static bool dropEditing = false;
                float drop = dropEditing ? dropEdit : static_cast< float >( stacker.drizzleDrop() );
                ImGui::SetNextItemWidth( ImGui::GetFontSize() * 6 );
                ImGui::SliderFloat( "Drop", &drop, 0.3f, 1.0f, "%.2f" );
                dropEditing = ImGui::IsItemActive();
                dropEdit = drop;
                if( ImGui::IsItemDeactivatedAfterEdit() )
                {
                    stacker.setMethod( StackMethod::Drizzle, scales[ chosen ], drop );
                }

                ImGui::SetItemTooltip( "Width of each pixel's drop, in pixels: smaller is sharper but needs more frames\n"
                                       "(and more drift between them) to fill the grid. 0.7 is a good start." );
            }

            const Stacker::Status status = stacker.status();
            {
                static const char* const how[] = { "", ", raw average", ", drizzled", ", kernel merged", ", Wronski merged" };
                char scaleText[ 32 ] = "";
                if( status.m_drizzle > 1 )
                {
                    std::snprintf( scaleText, sizeof( scaleText ), " %gx", status.m_drizzle );
                }

                char windowText[ 48 ] = "";
                if( status.m_method == StackMethod::Average && stacker.window() > 0 && status.m_stacked > 0 )
                {
                    std::snprintf( windowText, sizeof( windowText ), " of the last %d", std::min( status.m_stacked, stacker.window() ) );
                }

                ImGui::Text( "%d frames stacked%s%s%s", status.m_stacked, status.m_stacked > 0 ? how[ static_cast< int >( status.m_method ) ] : "",
                             status.m_stacked > 0 ? scaleText : "", windowText );
            }
            if( status.m_rejected > 0 || status.m_skipped > 0 )
            {
                ImGui::TextDisabled( "%d not aligned, %d skipped (still busy)", status.m_rejected, status.m_skipped );
            }

            if( status.m_stacked > 1 && status.m_method != StackMethod::Average )
            {
                ImGui::TextDisabled( "Last: shift %.1f, %.1f px, turned %.2f\u00b0, match %.2f, %.0f ms", status.m_dx, status.m_dy, status.m_angle,
                                     status.m_match, status.m_ms );
                ImGui::SetItemTooltip( "The last frame's place against the first, and how well it matched the stack (1: exactly).\n"
                                       "The scene may move steadily (drift, field rotation): each frame's place is predicted\n"
                                       "from the last ones, and frames that match much worse than those are left out." );
            }

            if( !status.m_problem.empty() )
            {
                ImGui::TextColored( ImVec4( 1.0f, 0.65f, 0.25f, 1.0f ), "%s", status.m_problem.c_str() );
            }
        }

        ImGui::SeparatorText( "Overlay" );
        ImGui::Checkbox( "Crosshair (X)", &a_viewer.m_crosshair );
        ImGui::SameLine();
        ImGui::Checkbox( "Circles", &a_viewer.m_circles );
        ImGui::SameLine();
        if( ImGui::Button( "Centre" ) )
        {
            a_viewer.m_crossCentre = ImVec2( 0.5f, 0.5f );
        }

        ImGui::SetItemTooltip( "Moves the crosshair and circles back to the image's centre" );
        ImGui::TextDisabled( "Ctrl+click: move their centre there" );
        ImGui::TextUnformatted( "Profile (G)" );
        ImGui::SameLine();
        static const char* const sm_profiles[] = { "Off", "Horizontal", "Vertical", "Horizontal, 2x2 blocks", "Vertical, 2x2 blocks" };
        ImGui::SetNextItemWidth( -FLT_MIN );
        ImGui::Combo( "##profile", &a_viewer.m_profile, sm_profiles, IM_ARRAYSIZE( sm_profiles ) );
        ImGui::SetItemTooltip( "The values along the crosshair's row (horizontal, in a strip under the image) or column\n"
                               "(vertical, in a strip to its right), lined up with the image, as they came from the camera,\n"
                               "one line per colour, scaled to the values in view. Colour cameras show each sample of the\n"
                               "row or column, so its two colours; with 2x2 blocks, the Bayer blocks along the pair of rows\n"
                               "or columns the crosshair is in: red, green (the two averaged) and blue, at half the resolution" );
        ImGui::Checkbox( "Loupe (L)", &a_viewer.m_loupe );
        ImGui::SetItemTooltip( "Shows the pixels around the mouse enlarged, beside it" );
        if( a_viewer.m_measureImage >= 0 )
        {
            ImGui::TextUnformatted( a_viewer.measureText().c_str() );
            ImGui::SameLine();
            if( ImGui::SmallButton( "Clear##measure" ) )
            {
                a_viewer.clearMeasure();
            }
        }
        else
        {
            ImGui::TextDisabled( "Right-drag on the image: measure" );
        }

        if( a_viewer.m_loupe )
        {
            ImGui::SameLine();
            ImGui::SetNextItemWidth( -FLT_MIN );
            ImGui::SliderInt( "##loupe", &a_viewer.m_loupeZoom, 2, 16, "%dx" );
        }

        if( a_frame.m_images.size() > 1 )
        {
            ImGui::SeparatorText( "View" );
            int view = static_cast< int >( a_viewer.m_view );
            ImGui::RadioButton( "Left (6)", &view, static_cast< int >( View::Left ) );
            ImGui::SameLine();
            ImGui::RadioButton( "Right (7)", &view, static_cast< int >( View::Right ) );
            ImGui::SameLine();
            ImGui::RadioButton( "Both (5)", &view, static_cast< int >( View::Both ) );
            a_viewer.m_view = static_cast< View >( view );
        }

        ImGui::SeparatorText( "Zoom" );
        ImGui::Checkbox( "Fit to window (F)", &a_viewer.m_fit );
        ImGui::SameLine();
        if( ImGui::Button( "1:1" ) )
        {
            a_viewer.m_fit = false;
            a_viewer.m_zoom = 1.0f;
        }

        float percent = a_viewer.m_zoom * 100.0f;
        ImGui::SetNextItemWidth( -FLT_MIN );
        if( ImGui::SliderFloat( "##zoom", &percent, 2.0f, 1600.0f, "%.0f %%", ImGuiSliderFlags_Logarithmic ) )
        {
            a_viewer.m_fit = false;
            a_viewer.m_zoom = percent / 100.0f;
        }

        ImGui::TextDisabled( "Wheel: zoom, drag: move" );
        ImGui::Separator();
        ImGui::Checkbox( "Pause (space)", &a_viewer.m_paused );
        ImGui::Checkbox( "Camera settings (C)", &a_viewer.m_showCamera );
        if( !a_camera.connected() )
        {
            ImGui::SetItemTooltip( "Shown while a SensorInterface (e.g. --interface ASI or ARAVIS) runs" );
            if( a_viewer.m_showCamera )
            {
                ImGui::SameLine();
                ImGui::TextDisabled( "(no SensorInterface)" );
            }
        }

        ImGui::TextDisabled( "Q: quit" );
    }

    // The mouse cursor, set here instead of by ImGui's GLFW backend: GLFW's hidden cursor mode does not hide the
    // cursor on every Wayland compositor (KDE's among them), so where ImGui asks for none, over the image, the
    // cursor is a small crosshair image instead. glfwTerminate() destroys the cursors.
    class Cursors
    {
    public:
        Cursors( GLFWwindow* a_window, float a_scale )
            : m_window( a_window )
        {
            const std::pair< ImGuiMouseCursor, int > shapes[] = {
                { ImGuiMouseCursor_Arrow, GLFW_ARROW_CURSOR },
                { ImGuiMouseCursor_TextInput, GLFW_IBEAM_CURSOR },
                { ImGuiMouseCursor_ResizeAll, GLFW_RESIZE_ALL_CURSOR },
                { ImGuiMouseCursor_ResizeNS, GLFW_RESIZE_NS_CURSOR },
                { ImGuiMouseCursor_ResizeEW, GLFW_RESIZE_EW_CURSOR },
                { ImGuiMouseCursor_ResizeNESW, GLFW_RESIZE_NESW_CURSOR },
                { ImGuiMouseCursor_ResizeNWSE, GLFW_RESIZE_NWSE_CURSOR },
                { ImGuiMouseCursor_Hand, GLFW_POINTING_HAND_CURSOR },
                { ImGuiMouseCursor_NotAllowed, GLFW_NOT_ALLOWED_CURSOR },
            };

            for( const auto& [ wanted, shape ] : shapes )
            {
                m_standard[ wanted ] = glfwCreateStandardCursor( shape );
            }

            m_crosshair = crosshair( a_scale );
        }

        // Shows the cursor ImGui asks for in this frame; call after ImGui::Render().
        void update()
        {
            const ImGuiMouseCursor wanted = ImGui::GetMouseCursor();
            GLFWcursor* cursor = wanted == ImGuiMouseCursor_None ? m_crosshair : nullptr;
            if( wanted >= 0 && wanted < ImGuiMouseCursor_COUNT )
            {
                cursor = m_standard[ wanted ];
            }

            if( cursor == nullptr && wanted != ImGuiMouseCursor_None )
            {
                cursor = m_standard[ ImGuiMouseCursor_Arrow ];
            }

            if( !m_set || cursor != m_current )
            {
                glfwSetCursor( m_window, cursor );
                m_current = cursor;
                m_set = true;
            }
        }

    private:
        // White arms with a black outline and a gap in the middle, the hot spot on the centre pixel.
        static GLFWcursor* crosshair( float a_scale )
        {
            const int arm = std::max( 5, static_cast< int >( std::lround( 7.0f * a_scale ) ) );
            const int gap = std::max( 2, static_cast< int >( std::lround( 2.0f * a_scale ) ) );
            const int size = 2 * arm + 3;
            const int centre = size / 2;
            std::vector< unsigned char > pixels( static_cast< size_t >( size * size * 4 ), 0 );
            std::vector< bool > white( static_cast< size_t >( size * size ), false );
            for( int d = gap; d <= arm; d++ )
            {
                white[ centre * size + centre - d ] = true;
                white[ centre * size + centre + d ] = true;
                white[ ( centre - d ) * size + centre ] = true;
                white[ ( centre + d ) * size + centre ] = true;
            }

            for( int y = 0; y < size; y++ )
            {
                for( int x = 0; x < size; x++ )
                {
                    unsigned char* pixel = &pixels[ static_cast< size_t >( ( y * size + x ) * 4 ) ];
                    if( white[ y * size + x ] )
                    {
                        pixel[ 0 ] = pixel[ 1 ] = pixel[ 2 ] = 255;
                        pixel[ 3 ] = 255;
                        continue;
                    }

                    for( int dy = -1; dy <= 1 && pixel[ 3 ] == 0; dy++ )
                    {
                        for( int dx = -1; dx <= 1; dx++ )
                        {
                            const int nx = x + dx;
                            const int ny = y + dy;
                            if( nx >= 0 && ny >= 0 && nx < size && ny < size && white[ ny * size + nx ] )
                            {
                                pixel[ 3 ] = 200;
                                break;
                            }
                        }
                    }
                }
            }

            GLFWimage image{ size, size, pixels.data() };
            return glfwCreateCursor( &image, centre, centre );
        }

        GLFWwindow* m_window;
        GLFWcursor* m_standard[ ImGuiMouseCursor_COUNT ] = {};
        GLFWcursor* m_crosshair = nullptr;
        GLFWcursor* m_current = nullptr;
        bool m_set = false;
    };

    // Beside the crosshair cursor over an image: the pixel's position and value.
    void drawPixelLabel( const ImVec2& a_mouse, const char* a_text, float a_scale )
    {
        ImDrawList* draw = ImGui::GetForegroundDrawList();
        const ImVec2 m = a_mouse;
        const float arm = 7.0f * a_scale;
        // Below right of the crosshair, or on the other side where the window ends.
        const ImVec2 textSize = ImGui::CalcTextSize( a_text );
        const ImVec2 padding( 4.0f * a_scale, 2.0f * a_scale );
        const ImVec2 display = ImGui::GetIO().DisplaySize;
        const float offset = arm + 4.0f * a_scale;
        ImVec2 pos( m.x + offset, m.y + offset );
        if( pos.x + textSize.x + 2.0f * padding.x > display.x )
        {
            pos.x = m.x - offset - textSize.x - 2.0f * padding.x;
        }

        if( pos.y + textSize.y + 2.0f * padding.y > display.y )
        {
            pos.y = m.y - offset - textSize.y - 2.0f * padding.y;
        }

        draw->AddRectFilled( pos, ImVec2( pos.x + textSize.x + 2.0f * padding.x, pos.y + textSize.y + 2.0f * padding.y ),
                             IM_COL32( 0, 0, 0, 190 ), 3.0f * a_scale );
        draw->AddText( ImVec2( pos.x + padding.x, pos.y + padding.y ), IM_COL32( 255, 255, 255, 255 ), a_text );
    }

    // The pixels of a_image around (a_x, a_y), each a_zoom x a_zoom, in a square above left of the mouse (or on the
    // other side where the window ends); the centre pixel outlined.
    void drawLoupe( const ViewImage& a_image, int a_x, int a_y, int a_zoom, const ImVec2& a_mouse, float a_scale )
    {
        const cv::Mat& pixels = a_image.m_pixels;
        if( pixels.empty() || ( pixels.channels() != 1 && pixels.channels() != 3 ) )
        {
            return;
        }

        const float cell = static_cast< float >( a_zoom ) * a_scale;
        const int count = std::max( 3, static_cast< int >( 160.0f * a_scale / cell ) ) | 1;
        const float side = cell * count;
        const float offset = 14.0f * a_scale;
        const ImVec2 display = ImGui::GetIO().DisplaySize;
        ImVec2 pos( a_mouse.x - offset - side, a_mouse.y - offset - side );
        if( pos.x < 0 )
        {
            pos.x = a_mouse.x + offset;
        }

        if( pos.y < 0 )
        {
            pos.y = std::min( a_mouse.y + offset + 30.0f * a_scale, display.y - side );
        }

        ImDrawList* draw = ImGui::GetForegroundDrawList();
        const ImVec2 end( pos.x + side, pos.y + side );
        draw->AddRectFilled( pos, end, IM_COL32( 20, 20, 20, 255 ) );
        for( int row = 0; row < count; row++ )
        {
            for( int column = 0; column < count; column++ )
            {
                const int x = a_x + column - count / 2;
                const int y = a_y + row - count / 2;
                if( x < 0 || x >= pixels.cols || y < 0 || y >= pixels.rows )
                {
                    continue;
                }

                // m_pixels is grey or BGR.
                const uint8_t* pixel = pixels.ptr< uint8_t >( y ) + x * pixels.channels();
                const ImU32 colour = pixels.channels() == 1 ? IM_COL32( pixel[ 0 ], pixel[ 0 ], pixel[ 0 ], 255 ) : IM_COL32( pixel[ 2 ], pixel[ 1 ], pixel[ 0 ], 255 );
                const ImVec2 at( pos.x + column * cell, pos.y + row * cell );
                draw->AddRectFilled( at, ImVec2( at.x + cell, at.y + cell ), colour );
            }
        }

        const ImVec2 middle( pos.x + ( count / 2 ) * cell, pos.y + ( count / 2 ) * cell );
        draw->AddRect( ImVec2( middle.x - a_scale, middle.y - a_scale ), ImVec2( middle.x + cell + a_scale, middle.y + cell + a_scale ),
                       IM_COL32( 0, 0, 0, 220 ), 0.0f, ImDrawFlags_None, a_scale );
        draw->AddRect( middle, ImVec2( middle.x + cell, middle.y + cell ), IM_COL32( 255, 255, 255, 255 ), 0.0f, ImDrawFlags_None, a_scale );
        draw->AddRect( pos, end, IM_COL32( 160, 160, 160, 255 ), 0.0f, ImDrawFlags_None, a_scale );
    }

    // An image's drizzle scale: it has that many times the camera's pixels each way.
    double drizzleOf( const ViewFrame& a_frame, int a_image )
    {
        return a_image >= 0 && a_image < static_cast< int >( a_frame.m_images.size() ) ? std::max( 1.0, a_frame.m_images[ a_image ].m_drizzle ) : 1.0;
    }

    // When an image's drizzle scale changed (a drizzled stack shown or hidden), the selection and the distance
    // measured on it are moved to its new pixels. (The zoom is in camera pixels: drawImages() divides it.)
    void followScales( Viewer& a_viewer, const ViewFrame& a_frame )
    {
        a_viewer.m_imageScales.resize( a_frame.m_images.size(), 1.0 );
        for( int i = 0; i < static_cast< int >( a_frame.m_images.size() ); i++ )
        {
            const double scale = drizzleOf( a_frame, i );
            const double change = scale / a_viewer.m_imageScales[ i ];
            a_viewer.m_imageScales[ i ] = scale;
            if( change == 1.0 )
            {
                continue;
            }

            if( a_viewer.m_selectionImage == i )
            {
                const cv::Rect& old = a_viewer.m_selection;
                const int x = static_cast< int >( std::lround( old.x * change ) );
                const int y = static_cast< int >( std::lround( old.y * change ) );
                a_viewer.m_selection = cv::Rect( x, y, static_cast< int >( std::lround( old.br().x * change ) ) - x, static_cast< int >( std::lround( old.br().y * change ) ) - y );
                a_viewer.m_selectionStart = cv::Point( static_cast< int >( std::lround( a_viewer.m_selectionStart.x * change ) ),
                                                       static_cast< int >( std::lround( a_viewer.m_selectionStart.y * change ) ) );
            }

            if( a_viewer.m_measureImage == i )
            {
                a_viewer.m_measureFrom *= change;
                a_viewer.m_measureTo *= change;
            }
        }

        a_viewer.m_measureScale = drizzleOf( a_frame, a_viewer.m_measureImage );
    }

    // Fills the window's remaining space less a_reserve on the right and a_bottom below.
    void drawImages( Viewer& a_viewer, const std::vector< Shown >& a_shown, const ViewFrame& a_frame, float a_reserve, float a_bottom,
                     float a_scale )
    {
        a_viewer.m_hoverImage = -1;
        // The layout is in camera pixels: a drizzled image is drawn smaller by its scale, so it shows the same area.
        std::vector< float > scales;
        ImVec2 total( 0.0f, 0.0f );
        for( const Shown& shown : a_shown )
        {
            scales.push_back( static_cast< float >( drizzleOf( a_frame, shown.m_image ) ) );
            const ImVec2 size = shown.m_texture->size();
            total.x += size.x / scales.back();
            total.y = std::max( total.y, size.y / scales.back() );
        }

        ImVec2 available = ImGui::GetContentRegionAvail();
        available.x = std::max( 1.0f, available.x - a_reserve );
        available.y = std::max( 1.0f, available.y - a_bottom );
        // The profile's strip: under the image area (horizontal) or to its right (vertical), lined up with it.
        const ImVec2 area = available;
        const ImVec2 spacing = ImGui::GetStyle().ItemSpacing;
        const bool profile = a_viewer.m_profile != 0;
        const bool horizontalProfile = profile && a_viewer.horizontalProfile();
        const float strip = !profile ? 0.0f : horizontalProfile ? 130.0f * a_scale : 170.0f * a_scale;
        if( profile && horizontalProfile )
        {
            available.y = std::max( 1.0f, available.y - strip - spacing.y );
        }
        else if( profile )
        {
            available.x = std::max( 1.0f, available.x - strip - spacing.x );
        }
        if( a_viewer.m_fit && total.x > 0 && total.y > 0 )
        {
            a_viewer.m_zoom = std::max( 0.001f, std::min( available.x / total.x, available.y / total.y ) );
        }

        const float zoom = a_viewer.m_zoom;
        const ImVec2 shown( total.x * zoom, total.y * zoom );
        // With a profile, the image area is no bigger than the image, so the strip is right beside it and as long as
        // it, and the two are centred together in the space (what follows is kept in place after them).
        ImVec2 spare( 0.0f, 0.0f );
        if( a_viewer.m_profile != 0 )
        {
            if( shown.x + 1.0f < available.x )
            {
                spare.x = std::floor( ( available.x - shown.x - 1.0f ) / 2 );
                available.x = std::ceil( shown.x ) + 1.0f;
            }

            if( shown.y + 1.0f < available.y )
            {
                spare.y = std::floor( ( available.y - shown.y - 1.0f ) / 2 );
                available.y = std::ceil( shown.y ) + 1.0f;
            }

            ImGui::SetCursorPos( ImVec2( ImGui::GetCursorPosX() + spare.x, ImGui::GetCursorPosY() + spare.y ) );
        }

        const ImVec2 areaPos = ImGui::GetCursorScreenPos();

        // The image is centred when smaller than the area.
        const ImVec2 margin( std::max( 0.0f, ( available.x - shown.x ) / 2 ), std::max( 0.0f, ( available.y - shown.y ) / 2 ) );
        ImGui::SetNextWindowContentSize( ImVec2( shown.x + 2 * margin.x, shown.y + 2 * margin.y ) );
        if( a_viewer.m_pendingScroll.x >= 0 )
        {
            ImGui::SetNextWindowScroll( a_viewer.m_pendingScroll );
            a_viewer.m_pendingScroll = ImVec2( -1.0f, -1.0f );
        }

        ImGui::BeginChild( "images", ImVec2( available.x, available.y ), ImGuiChildFlags_None,
                           ImGuiWindowFlags_HorizontalScrollbar | ImGuiWindowFlags_NoScrollWithMouse );
        const ImVec2 origin = ImGui::GetCursorScreenPos();
        ImGui::SetCursorScreenPos( ImVec2( origin.x + margin.x, origin.y + margin.y ) );
        // Where each image is on the screen, and the part of the image area in view (less its scroll bars).
        ImDrawList* overlay = ImGui::GetWindowDrawList();
        const ImVec2 viewMin = overlay->GetClipRectMin();
        const ImVec2 viewMax = overlay->GetClipRectMax();
        std::vector< std::pair< ImVec2, ImVec2 > > places;
        // Screen pixels per pixel of each image.
        std::vector< float > zooms;
        for( size_t i = 0; i < a_shown.size(); i++ )
        {
            Texture* texture = a_shown[ i ].m_texture;
            zooms.push_back( zoom / scales[ i ] );
            texture->setFilter( zooms.back() );
            if( i > 0 )
            {
                ImGui::SameLine( 0.0f, 0.0f );
            }

            const ImVec2 size = texture->size();
            ImGui::Dummy( ImVec2( size.x * zooms.back(), size.y * zooms.back() ) );
            const ImVec2 min = ImGui::GetItemRectMin();
            const ImVec2 max = ImGui::GetItemRectMax();
            overlay->AddImage( ImTextureRef( texture->id() ), min, max );
            places.emplace_back( min, max );
        }

        // From an image's pixels (pixel x covering x to x + 1) to the screen, and back.
        const auto toScreen = [ & ]( size_t a_place, const cv::Point2d& a_point )
        {
            return ImVec2( places[ a_place ].first.x + static_cast< float >( a_point.x ) * zooms[ a_place ],
                           places[ a_place ].first.y + static_cast< float >( a_point.y ) * zooms[ a_place ] );
        };

        const auto toImage = [ & ]( size_t a_place, const ImVec2& a_screen )
        {
            return cv::Point2d( ( a_screen.x - places[ a_place ].first.x ) / zooms[ a_place ], ( a_screen.y - places[ a_place ].first.y ) / zooms[ a_place ] );
        };

        // A rectangle of an image's pixels on the screen.
        const auto rectOnScreen = [ & ]( size_t a_place, const cv::Rect& a_rect )
        {
            const ImVec2 a = toScreen( a_place, cv::Point2d( a_rect.x, a_rect.y ) );
            const ImVec2 b = toScreen( a_place, cv::Point2d( a_rect.br().x, a_rect.br().y ) );
            return std::pair< ImVec2, ImVec2 >( ImVec2( std::min( a.x, b.x ), std::min( a.y, b.y ) ), ImVec2( std::max( a.x, b.x ), std::max( a.y, b.y ) ) );
        };

        const auto centreOf = []( const cv::Point2d& a_pixel )
        {
            return cv::Point2d( a_pixel.x + 0.5, a_pixel.y + 0.5 );
        };

        const ImGuiIO& io = ImGui::GetIO();
        // The crosshair and the circles, each on its own, around the same centre (a place in the view); a profile shows
        // the crosshair's line it follows.
        if( a_viewer.m_crosshair || a_viewer.m_profile != 0 || a_viewer.m_circles )
        {
            const ImU32 colour = IM_COL32( 255, 70, 70, 210 );
            for( const auto& [ min, max ] : places )
            {
                const ImVec2 centre( min.x + a_viewer.m_crossCentre.x * ( max.x - min.x ), min.y + a_viewer.m_crossCentre.y * ( max.y - min.y ) );
                if( a_viewer.m_crosshair || ( a_viewer.m_profile != 0 && a_viewer.horizontalProfile() ) )
                {
                    overlay->AddLine( ImVec2( min.x, centre.y ), ImVec2( max.x, centre.y ), colour, a_scale );
                }

                if( a_viewer.m_crosshair || ( a_viewer.m_profile != 0 && !a_viewer.horizontalProfile() ) )
                {
                    overlay->AddLine( ImVec2( centre.x, min.y ), ImVec2( centre.x, max.y ), colour, a_scale );
                }

                if( a_viewer.m_circles )
                {
                    // At 5, 10 and 20 % of the image's height.
                    for( const float fraction : { 0.05f, 0.1f, 0.2f } )
                    {
                        overlay->AddCircle( centre, fraction * ( max.y - min.y ), colour, 0, a_scale );
                    }
                }
            }
        }

        // The selection, and the star found in it (its centre and half-flux radius).
        for( size_t i = 0; i < places.size(); i++ )
        {
            if( a_shown[ i ].m_image != a_viewer.m_selectionImage || a_viewer.m_selection.area() == 0 )
            {
                continue;
            }

            const auto [ from, to ] = rectOnScreen( i, a_viewer.m_selection );
            overlay->AddRect( from, to, IM_COL32( 255, 220, 60, 230 ), 0.0f, ImDrawFlags_None, a_scale );
            const int image = a_shown[ i ].m_image;
            if( image < int( a_frame.m_images.size() ) && a_frame.m_images[ image ].m_region.m_star )
            {
                const RegionStats& region = a_frame.m_images[ image ].m_region;
                overlay->AddCircle( toScreen( i, centreOf( region.m_centre ) ), std::max( 3.0f, float( region.m_hfr ) * zooms[ i ] ), IM_COL32( 80, 255, 120, 230 ), 0, a_scale );
            }
        }

        // The Bahtinov spikes found, within the region measured: the middle one green when in focus.
        const int measured = a_viewer.measuredImage( a_frame.m_images.size() );
        for( size_t i = 0; i < places.size() && a_viewer.m_bahtinov; i++ )
        {
            if( a_shown[ i ].m_image != measured || measured >= int( a_frame.m_images.size() ) )
            {
                continue;
            }

            const RegionStats& region = a_frame.m_images[ measured ].m_region;
            const BahtinovStats& bahtinov = region.m_bahtinov;
            if( !region.m_valid || !bahtinov.m_found )
            {
                continue;
            }

            const auto [ from, to ] = rectOnScreen( i, region.m_rect );
            overlay->PushClipRect( from, to, true );
            const double length = std::hypot( region.m_rect.width, region.m_rect.height );
            const bool focused = std::abs( bahtinov.m_offset ) < sm_bahtinovFocused;
            for( int line = 0; line < 3; line++ )
            {
                const ImU32 colour = line != bahtinov.m_middle ? IM_COL32( 80, 200, 255, 200 ) : focused ? IM_COL32( 90, 255, 120, 230 )
                                                                                                         : IM_COL32( 255, 160, 50, 230 );
                overlay->AddLine( toScreen( i, centreOf( bahtinov.m_points[ line ] - bahtinov.m_directions[ line ] * length ) ),
                                  toScreen( i, centreOf( bahtinov.m_points[ line ] + bahtinov.m_directions[ line ] * length ) ), colour, a_scale );
            }

            overlay->AddCircle( toScreen( i, centreOf( bahtinov.m_crossing ) ), 4.0f * a_scale, IM_COL32( 255, 255, 255, 230 ), 0, a_scale );
            overlay->PopClipRect();
        }

        // The field measurement: the 3x3 grid, each ninth's median HFR, and the brightest stars used.
        for( size_t i = 0; i < places.size() && a_viewer.m_field; i++ )
        {
            const int image = a_shown[ i ].m_image;
            if( image != a_viewer.shownImage( a_frame.m_images.size() ) || image >= int( a_frame.m_images.size() ) || !a_frame.m_images[ image ].m_field.m_valid )
            {
                continue;
            }

            const FieldStats& field = a_frame.m_images[ image ].m_field;
            const auto& [ min, max ] = places[ i ];
            const ImU32 gridColour = IM_COL32( 255, 255, 255, 70 );
            // The image in thirds.
            for( int line = 1; line < FieldStats::sm_tiles; line++ )
            {
                const float x = min.x + ( max.x - min.x ) * line / FieldStats::sm_tiles;
                const float y = min.y + ( max.y - min.y ) * line / FieldStats::sm_tiles;
                overlay->AddLine( ImVec2( x, min.y ), ImVec2( x, max.y ), gridColour, a_scale );
                overlay->AddLine( ImVec2( min.x, y ), ImVec2( max.x, y ), gridColour, a_scale );
            }

            for( const FieldStar& star : field.m_shown )
            {
                overlay->AddCircle( toScreen( i, centreOf( cv::Point2d( star.m_centre.x, star.m_centre.y ) ) ), std::max( 3.0f * a_scale, star.m_hfr * zooms[ i ] ),
                                    IM_COL32( 120, 190, 255, 150 ), 0, a_scale );
            }

            double best = 1e9;
            double worst = 0;
            for( const double hfr : field.m_hfr )
            {
                if( hfr > 0 )
                {
                    best = std::min( best, hfr );
                    worst = std::max( worst, hfr );
                }
            }

            for( int t = 0; t < FieldStats::sm_tiles * FieldStats::sm_tiles; t++ )
            {
                if( field.m_hfr[ t ] <= 0 )
                {
                    continue;
                }

                char text[ 32 ];
                std::snprintf( text, sizeof( text ), "%.2f", field.m_hfr[ t ] );
                const ImVec2 textSize = ImGui::CalcTextSize( text );
                const ImVec2 centre = toScreen( i, cv::Point2d( field.m_size.width * ( t % FieldStats::sm_tiles + 0.5 ) / FieldStats::sm_tiles,
                                                                field.m_size.height * ( t / FieldStats::sm_tiles + 0.5 ) / FieldStats::sm_tiles ) );
                const ImVec2 at( centre.x - textSize.x / 2, centre.y - textSize.y / 2 );
                overlay->AddRectFilled( ImVec2( at.x - 4 * a_scale, at.y - 2 * a_scale ), ImVec2( at.x + textSize.x + 4 * a_scale, at.y + textSize.y + 2 * a_scale ),
                                        IM_COL32( 0, 0, 0, 170 ), 3 * a_scale );
                overlay->AddText( at, rating( field.m_hfr[ t ], best, worst ), text );
            }
        }

        // The distance measured: a line between the two pixels' centres, with its length beside it.
        const auto pixelCentre = [ & ]( size_t a_place )
        {
            const ImVec2 size = a_shown[ a_place ].m_texture->size();
            const cv::Point2d point = toImage( a_place, io.MousePos );
            return cv::Point2d( std::clamp( std::floor( point.x ), 0.0, double( size.x ) - 1 ) + 0.5, std::clamp( std::floor( point.y ), 0.0, double( size.y ) - 1 ) + 0.5 );
        };

        for( size_t i = 0; i < places.size(); i++ )
        {
            if( a_shown[ i ].m_image != a_viewer.m_measureImage )
            {
                continue;
            }

            if( a_viewer.m_measuring )
            {
                a_viewer.m_measureTo = pixelCentre( i );
                if( !ImGui::IsMouseDown( ImGuiMouseButton_Right ) )
                {
                    a_viewer.m_measuring = false;
                    // A click without dragging clears it.
                    if( a_viewer.m_measureTo == a_viewer.m_measureFrom )
                    {
                        a_viewer.clearMeasure();
                        continue;
                    }
                }
            }

            const ImVec2 from = toScreen( i, a_viewer.m_measureFrom );
            const ImVec2 to = toScreen( i, a_viewer.m_measureTo );
            const ImU32 colour = IM_COL32( 255, 230, 80, 255 );
            overlay->AddLine( from, to, IM_COL32( 0, 0, 0, 200 ), 3.0f * a_scale );
            overlay->AddLine( from, to, colour, a_scale );
            overlay->AddCircle( from, 3.0f * a_scale, colour, 0, a_scale );
            overlay->AddCircle( to, 3.0f * a_scale, colour, 0, a_scale );
            const std::string text = a_viewer.measureText();
            const ImVec2 textSize = ImGui::CalcTextSize( text.c_str() );
            const ImVec2 at( ( from.x + to.x ) / 2 + 8 * a_scale, ( from.y + to.y ) / 2 - textSize.y - 8 * a_scale );
            overlay->AddRectFilled( ImVec2( at.x - 4 * a_scale, at.y - 2 * a_scale ), ImVec2( at.x + textSize.x + 4 * a_scale, at.y + textSize.y + 2 * a_scale ),
                                    IM_COL32( 0, 0, 0, 180 ), 3 * a_scale );
            overlay->AddText( at, colour, text.c_str() );
        }

        // Shift+drag selects; the pixel under the mouse is followed until the button is let go, also outside.
        const auto pixelAt = [ & ]( size_t a_place )
        {
            const ImVec2 size = a_shown[ a_place ].m_texture->size();
            const cv::Point2d point = toImage( a_place, io.MousePos );
            return cv::Point( std::clamp( static_cast< int >( std::floor( point.x ) ), 0, static_cast< int >( size.x ) ),
                              std::clamp( static_cast< int >( std::floor( point.y ) ), 0, static_cast< int >( size.y ) ) );
        };

        if( a_viewer.m_selecting )
        {
            for( size_t i = 0; i < places.size(); i++ )
            {
                if( a_shown[ i ].m_image == a_viewer.m_selectionImage )
                {
                    const cv::Point end = pixelAt( i );
                    a_viewer.m_selection = cv::Rect( a_viewer.m_selectionStart, end );
                }
            }

            if( !ImGui::IsMouseDown( ImGuiMouseButton_Left ) )
            {
                a_viewer.m_selecting = false;
                // A click without dragging clears it.
                if( a_viewer.m_selection.width < 3 || a_viewer.m_selection.height < 3 )
                {
                    a_viewer.clearSelection();
                }
            }
        }

        if( ImGui::IsWindowHovered() )
        {
            for( size_t i = 0; i < places.size(); i++ )
            {
                const auto& [ min, max ] = places[ i ];
                if( io.MousePos.x < min.x || io.MousePos.y < min.y || io.MousePos.x >= max.x || io.MousePos.y >= max.y )
                {
                    continue;
                }

                const ImVec2 size = a_shown[ i ].m_texture->size();
                const cv::Point2d point = toImage( i, io.MousePos );
                a_viewer.m_hoverImage = a_shown[ i ].m_image;
                a_viewer.m_hoverX = std::clamp( static_cast< int >( std::floor( point.x ) ), 0, static_cast< int >( size.x ) - 1 );
                a_viewer.m_hoverY = std::clamp( static_cast< int >( std::floor( point.y ) ), 0, static_cast< int >( size.y ) - 1 );
                if( io.KeyCtrl && ImGui::IsMouseClicked( ImGuiMouseButton_Left ) )
                {
                    a_viewer.m_crossCentre = ImVec2( ( io.MousePos.x - min.x ) / ( max.x - min.x ), ( io.MousePos.y - min.y ) / ( max.y - min.y ) );
                }
                else if( io.KeyShift && ImGui::IsMouseClicked( ImGuiMouseButton_Left ) )
                {
                    a_viewer.clearSelection();
                    a_viewer.m_selecting = true;
                    a_viewer.m_selectionImage = a_shown[ i ].m_image;
                    a_viewer.m_selectionStart = pixelAt( i );
                    a_viewer.m_selection = cv::Rect( a_viewer.m_selectionStart, a_viewer.m_selectionStart );
                }
                else if( ImGui::IsMouseClicked( ImGuiMouseButton_Right ) )
                {
                    a_viewer.m_measuring = true;
                    a_viewer.m_measureImage = a_shown[ i ].m_image;
                    a_viewer.m_measureFrom = pixelCentre( i );
                    a_viewer.m_measureTo = a_viewer.m_measureFrom;
                }
            }

            // Zooms around the point under the mouse.
            if( io.MouseWheel != 0.0f && total.x > 0 )
            {
                const float newZoom = std::clamp( zoom * std::pow( 1.25f, io.MouseWheel ), 0.02f, 16.0f );
                const ImVec2 mouse( io.MousePos.x - ImGui::GetWindowPos().x, io.MousePos.y - ImGui::GetWindowPos().y );
                const ImVec2 point( ( ImGui::GetScrollX() + mouse.x - margin.x ) / zoom, ( ImGui::GetScrollY() + mouse.y - margin.y ) / zoom );
                a_viewer.m_fit = false;
                a_viewer.m_zoom = newZoom;
                a_viewer.m_pendingScroll = ImVec2( std::max( 0.0f, point.x * newZoom - mouse.x ), std::max( 0.0f, point.y * newZoom - mouse.y ) );
            }

            if( ImGui::IsMouseDragging( ImGuiMouseButton_Left ) && !a_viewer.m_selecting )
            {
                ImGui::SetScrollX( ImGui::GetScrollX() - io.MouseDelta.x );
                ImGui::SetScrollY( ImGui::GetScrollY() - io.MouseDelta.y );
                // A move cursor while the image is dragged.
                ImGui::SetMouseCursor( ImGuiMouseCursor_ResizeAll );
            }
            else if( a_viewer.m_hoverImage >= 0 && a_viewer.m_hoverImage < static_cast< int >( a_frame.m_images.size() ) )
            {
                const ViewImage& image = a_frame.m_images[ a_viewer.m_hoverImage ];
                if( a_viewer.m_hoverX < image.m_raw.cols && a_viewer.m_hoverY < image.m_raw.rows )
                {
                    char text[ 200 ];
                    std::snprintf( text, sizeof( text ), "%d, %d  %s", a_viewer.m_hoverX, a_viewer.m_hoverY,
                                   pixelText( image, a_viewer.m_hoverX, a_viewer.m_hoverY ).c_str() );
                    ImGui::SetMouseCursor( ImGuiMouseCursor_None );
                    drawPixelLabel( io.MousePos, text, a_scale );
                    if( a_viewer.m_loupe )
                    {
                        drawLoupe( image, a_viewer.m_hoverX, a_viewer.m_hoverY, a_viewer.m_loupeZoom, io.MousePos, a_scale );
                    }
                }
            }
        }

        ImGui::EndChild();

        // The profile along the crosshair in its strip: the horizontal one of each image under it; the vertical one of
        // the selected image, or of the first without a selection (images side by side share the rows).
        if( a_viewer.m_profile != 0 )
        {
            const bool horizontal = a_viewer.horizontalProfile();
            ImGui::SetCursorScreenPos( horizontal ? ImVec2( areaPos.x, areaPos.y + available.y + spacing.y )
                                                  : ImVec2( areaPos.x + available.x + spacing.x, areaPos.y ) );
            ImGui::BeginChild( "profile", horizontal ? ImVec2( available.x, strip ) : ImVec2( strip, available.y ), ImGuiChildFlags_Borders,
                               ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse );
            ImDrawList* draw = ImGui::GetWindowDrawList();
            const ImVec2 stripMin = draw->GetClipRectMin();
            const ImVec2 stripMax = draw->GetClipRectMax();
            size_t only = 0;
            for( size_t i = 0; i < a_shown.size(); i++ )
            {
                only = a_shown[ i ].m_image == a_viewer.m_selectionImage ? i : only;
            }

            for( size_t i = 0; i < places.size(); i++ )
            {
                const int image = a_shown[ i ].m_image;
                if( ( !horizontal && i != only ) || image < 0 || image >= int( a_frame.m_images.size() ) )
                {
                    continue;
                }

                drawProfile( draw, a_frame.m_images[ image ], horizontal, a_viewer.profileBlocks(), a_viewer.m_crossCentre, places[ i ].first, places[ i ].second,
                             viewMin, viewMax, stripMin, stripMax, a_scale );
            }

            ImGui::EndChild();
            // What follows goes after the whole space, as without a profile.
            ImGui::SetCursorScreenPos( ImVec2( areaPos.x - spare.x, areaPos.y - spare.y ) );
            ImGui::Dummy( area );
        }
    }
}

int main( int argc, char** argv )
{
    std::string inputName = "XI_IMG";
    std::string stretch = "0";
    ProgArgs::init( argc, argv );
    ProgArgs::addOptionDefaults( "input_name", &inputName, "Input stream name" );
    ProgArgs::addOptionDefaults( "stretch", &stretch, "1: start with the display stretch on" );
    if( ProgArgs::contains( "input_name" ) )
    {
        inputName = ProgArgs::value( "input_name" );
    }

    if( ProgArgs::contains( "stretch" ) )
    {
        stretch = ProgArgs::value( "stretch" );
    }

    // More threads make the conversion no faster: with one per core (TBB), each full-size frame cost ten times the
    // CPU time in threads waiting for work (measured: 4 threads 3.3 ms and 13 ms CPU, 32 threads 4.8 ms and 132 ms).
    cv::setNumThreads( 4 );
    std::signal( SIGINT, quitHandler );
    std::signal( SIGTERM, quitHandler );
    glfwSetErrorCallback( glfwError );
    if( !glfwInit() )
    {
        std::cerr << "glfwInit failed." << std::endl;
        return 1;
    }

    glfwWindowHint( GLFW_CONTEXT_VERSION_MAJOR, 3 );
    glfwWindowHint( GLFW_CONTEXT_VERSION_MINOR, 3 );
    glfwWindowHint( GLFW_OPENGL_PROFILE, GLFW_OPENGL_CORE_PROFILE );
    // Matches sepia-cuttlefish.desktop, which the task bar takes the icon from.
    glfwWindowHintString( GLFW_WAYLAND_APP_ID, "sepia-cuttlefish" );
    glfwWindowHintString( GLFW_X11_CLASS_NAME, "sepia-cuttlefish" );
    glfwWindowHintString( GLFW_X11_INSTANCE_NAME, "sepia-cuttlefish" );
    GLFWwindow* window = glfwCreateWindow( 1600, 1000, ( "Cuttlefish - " + inputName ).c_str(), nullptr, nullptr );
    if( !window )
    {
        glfwTerminate();
        return 1;
    }

    glfwMakeContextCurrent( window );
    // No vsync: on Wayland a vsynced swap blocks while the window is hidden (minimised, another desktop), and
    // the loop could not react to Ctrl+C then. The loop paces itself instead (see below).
    glfwSwapInterval( 0 );

    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.IniFilename = nullptr;
    ImGui::StyleColorsDark();
    float scaleX = 1.0f;
    float scaleY = 1.0f;
    glfwGetWindowContentScale( window, &scaleX, &scaleY );
    ImGui::GetStyle().ScaleAllSizes( scaleX );
    ImGui::GetStyle().FontScaleDpi = scaleX;
    ImGui_ImplGlfw_InitForOpenGL( window, true );
    ImGui_ImplOpenGL3_Init( "#version 330" );
    // The cursor is set by Cursors, not by the backend.
    io.ConfigFlags |= ImGuiConfigFlags_NoMouseCursorChange;
    Cursors cursors( window, scaleX );

    {
        FrameSource source( inputName );
        source.m_stretch = stretch == "1";
        Viewer viewer;
        viewer.m_histogram = viewer.m_histogram || source.m_stretch;
        ViewFrame frame;
        std::vector< Texture > textures( 2 );
        std::string streamName = inputName;
        std::string title = inputName;
        double nextDraw = 0;
        // The settings of SensorInterface's cameras, over SepiaComm; messages wake the loop.
        sepia::comm2::ScopedMessageSender sender;
        CameraControl camera;
        camera.selectStream( inputName );
        CameraPanel cameraPanel;
        Capture capture;
        sepia::comm2::ImGuiMessageReceiver receiver( &camera, []
        { glfwPostEmptyEvent(); } );

        while( !g_quit && !glfwWindowShouldClose( window ) )
        {
            // Redraws at most 60 times a second while frames come or the window is used, 20 times otherwise. Events
            // that wake the loop earlier (e.g. the compositor's frame callback after each swap) are handled
            // without drawing, so the loop does not run as fast as it can.
            const double now = glfwGetTime();
            if( now < nextDraw )
            {
                glfwWaitEventsTimeout( nextDraw - now );
            }
            else
            {
                glfwPollEvents();
            }

            receiver.poll();
            camera.poll();
            if( glfwGetTime() < nextDraw && !glfwWindowShouldClose( window ) && !g_quit )
            {
                continue;
            }

            const bool streaming = !viewer.m_paused && source.state() == FrameSource::State::Streaming;
            const bool used = glfwGetWindowAttrib( window, GLFW_FOCUSED ) || glfwGetWindowAttrib( window, GLFW_HOVERED );
            nextDraw = glfwGetTime() + ( streaming || used ? 1.0 / 60 : 0.05 );
            source.m_analyse = viewer.m_histogram;
            source.m_manualStretch = viewer.m_manualStretch;
            source.m_manualBlack = viewer.m_black;
            source.m_manualWhite = viewer.m_white;
            source.m_midtone = viewer.m_midtone;
            source.m_highlightClipped = viewer.m_highlightClipped;
            source.m_saturationLevel = viewer.m_customSaturation ? static_cast< uint32_t >( viewer.m_saturationLevel ) : 0u;
            source.m_bahtinov = viewer.m_bahtinov;
            source.m_field = viewer.m_field;
            source.m_fieldImage = viewer.shownImage( frame.m_images.size() );
            // The stack is of the image shown: another starts it again.
            const int stackImage = viewer.shownImage( frame.m_images.size() );
            if( stackImage != viewer.m_stackImage )
            {
                viewer.m_stackImage = stackImage;
                source.stacker().reset();
            }

            source.m_stackImage = stackImage;
            // The selection, or the whole image for the focus values without one (cut to the image's size).
            if( viewer.m_selecting )
            {
                source.setSelection( -1, cv::Rect() );
            }
            else if( viewer.m_selectionImage >= 0 )
            {
                source.setSelection( viewer.m_selectionImage, viewer.m_selection );
            }
            else
            {
                source.setSelection( viewer.measuredImage( frame.m_images.size() ), cv::Rect( 0, 0, 1 << 30, 1 << 30 ) );
            }

            if( !viewer.m_paused && source.take( frame ) )
            {
                for( size_t i = 0; i < frame.m_images.size() && i < textures.size(); i++ )
                {
                    textures[ i ].upload( frame.m_images[ i ].m_pixels );
                }

                // Manual levels are of one pixel depth: with another, the stretch is automatic again.
                if( !frame.m_images.empty() && frame.m_images[ 0 ].m_bpp != viewer.m_stretchBpp )
                {
                    viewer.m_stretchBpp = frame.m_images[ 0 ].m_bpp;
                    viewer.m_manualStretch = false;
                }

                // A selection outside a changed image no longer applies; else its focus values join the history.
                const int selected = viewer.m_selectionImage;
                if( selected >= int( frame.m_images.size() ) ||
                    ( selected >= 0 && !viewer.m_selecting &&
                      ( viewer.m_selection & cv::Rect( 0, 0, frame.m_images[ selected ].m_raw.cols, frame.m_images[ selected ].m_raw.rows ) ) !=
                          viewer.m_selection ) )
                {
                    viewer.clearSelection();
                }

                const int measured = viewer.measuredImage( frame.m_images.size() );
                const bool measuredSelection = viewer.m_selectionImage >= 0;
                if( measured != viewer.m_focusImage || measuredSelection != viewer.m_focusSelection )
                {
                    viewer.m_focusImage = measured;
                    viewer.m_focusSelection = measuredSelection;
                    viewer.clearHistory();
                }

                // Not this frame's values when the image changed: they are still of what was measured before.
                else if( measured >= 0 && measured < int( frame.m_images.size() ) && frame.m_images[ measured ].m_region.m_valid )
                {
                    const RegionStats& region = frame.m_images[ measured ].m_region;
                    const double time = glfwGetTime();
                    if( region.m_star )
                    {
                        viewer.m_hfrHistory.emplace_back( time, static_cast< float >( region.m_hfr ) );
                    }

                    viewer.m_contrastHistory.emplace_back( time, static_cast< float >( region.m_contrast ) );
                    for( auto* history : { &viewer.m_hfrHistory, &viewer.m_contrastHistory } )
                    {
                        while( !history->empty() && history->front().first < time - 60.0 )
                        {
                            history->pop_front();
                        }
                    }
                }
            }

            if( source.name() != title )
            {
                title = source.name();
                glfwSetWindowTitle( window, ( "Cuttlefish - " + title ).c_str() );
            }

            ImGui_ImplOpenGL3_NewFrame();
            ImGui_ImplGlfw_NewFrame();
            ImGui::NewFrame();
            handleKeys( window, source, viewer, frame, camera, capture );

            const ImGuiViewport* viewport = ImGui::GetMainViewport();
            ImGui::SetNextWindowPos( viewport->WorkPos );
            ImGui::SetNextWindowSize( viewport->WorkSize );
            ImGui::PushStyleVar( ImGuiStyleVar_WindowRounding, 0.0f );
            ImGui::Begin( "Cuttlefish", nullptr,
                          ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoBringToFrontOnFocus |
                              ImGuiWindowFlags_NoSavedSettings );
            ImGui::PopStyleVar();
            ImGui::BeginChild( "panel", ImVec2( 290.0f * scaleX, 0 ), ImGuiChildFlags_Borders );
            drawPanel( source, viewer, frame, streamName, camera, capture, scaleX );
            ImGui::EndChild();
            ImGui::SameLine();
            const bool showCamera = viewer.m_showCamera && camera.connected();
            const float cameraWidth = 480.0f * scaleX;
            const float reserve = showCamera ? cameraWidth + ImGui::GetStyle().ItemSpacing.x : 0.0f;

            // What to show: the images of the chosen view that have been received.
            std::vector< Shown > shown;
            const size_t count = frame.m_images.size();
            if( viewer.m_view == View::Both && count > 1 )
            {
                shown = { { &textures[ 0 ], 0 }, { &textures[ 1 ], 1 } };
            }
            else if( viewer.m_view == View::Right && count > 1 )
            {
                shown.push_back( { &textures[ 1 ], 1 } );
            }
            else if( count > 0 )
            {
                shown.push_back( { &textures[ 0 ], 0 } );
            }

            // The image, and below it the focus values while there is a selection.
            const bool focus = viewer.m_focus;
            const float focusHeight = focus ? 120.0f * scaleX : 0.0f;
            const float spacing = focus ? ImGui::GetStyle().ItemSpacing.y : 0.0f;
            ImGui::BeginGroup();
            if( shown.empty() || !shown[ 0 ].m_texture->valid() )
            {
                viewer.m_hoverImage = -1;
                ImGui::BeginChild( "images", ImVec2( -reserve, -( focusHeight + spacing ) ) );
                ImGui::PushTextWrapPos( 0.0f );
                ImGui::TextDisabled( "No image yet. For a camera of SensorInterface, switch its Video on in the camera settings." );
                ImGui::PopTextWrapPos();
                ImGui::EndChild();
            }
            else
            {
                followScales( viewer, frame );
                drawImages( viewer, shown, frame, reserve, focusHeight + spacing, scaleX );
            }

            if( focus )
            {
                ImGui::BeginChild( "focus", ImVec2( -reserve, focusHeight ), ImGuiChildFlags_Borders );
                drawFocus( viewer, frame, scaleX );
                ImGui::EndChild();
            }

            ImGui::EndGroup();

            if( showCamera )
            {
                ImGui::SameLine();
                ImGui::BeginChild( "camera", ImVec2( 0, 0 ), ImGuiChildFlags_Borders );
                if( cameraPanel.draw( camera ) && camera.camera() )
                {
                    // Its stream, and its image when cameras share the stream.
                    if( camera.camera()->stream_name() != source.name() )
                    {
                        streamName = camera.camera()->stream_name();
                        source.setName( streamName );
                    }

                    viewer.m_view = camera.camera()->image_index() == 1 ? View::Right : View::Left;
                }

                ImGui::EndChild();
            }

            ImGui::End();
            ImGui::Render();
            cursors.update();
            int width = 0;
            int height = 0;
            glfwGetFramebufferSize( window, &width, &height );
            glViewport( 0, 0, width, height );
            glClearColor( 0.08f, 0.08f, 0.08f, 1.0f );
            glClear( GL_COLOR_BUFFER_BIT );
            ImGui_ImplOpenGL3_RenderDrawData( ImGui::GetDrawData() );
            glfwSwapBuffers( window );
        }

        // The textures are deleted here, while the OpenGL context still exists.
    }

    ImGui_ImplOpenGL3_Shutdown();
    ImGui_ImplGlfw_Shutdown();
    ImGui::DestroyContext();
    glfwDestroyWindow( window );
    glfwTerminate();
    return 0;
}
