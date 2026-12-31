#ifndef CAMERA_CONTROL_H
#define CAMERA_CONTROL_H
#include "camera_msgs.pb.h"
#include <chrono>
#include <map>
#include <sepia/comm2/observer.h>
#include <string>
#include <vector>

// The cameras of every SensorInterface that answers camera_msgs.proto (ASI, Aravis, ...), and the features of the
// selected one, kept up to date over SepiaComm; and the commands to change them. Changes made by other programs
// show up too. No user interface: see cameraui.h.
class CameraControl : public sepia::comm2::Observer< camera_msgs::CameraList >,
                      public sepia::comm2::Observer< camera_msgs::Features >
{
public:
    // Sends the periodic requests: the camera lists every two seconds, the selected camera's changing values every
    // second. Call it often.
    void poll();

    bool connected() const
    {
        return !m_cameras.empty();
    }

    // Of all SensorInterfaces, sorted by key.
    const std::vector< camera_msgs::CameraEntry >& cameras() const
    {
        return m_cameras;
    }

    // The selected camera, or nullptr.
    const camera_msgs::CameraEntry* camera() const;
    void select( const std::string& a_camera );
    // Selects the camera writing this image of the stream, now or when it shows up; false if no known camera does.
    bool selectStream( const std::string& a_streamName, uint32_t a_imageIndex = 0 );

    // The selected camera's features (empty until they arrive), in the camera's order.
    const std::vector< camera_msgs::Feature >& features() const
    {
        return m_features;
    }

    // Changes when another camera's features are shown, so the window can reset its fields.
    int featuresGeneration() const
    {
        return m_featuresGeneration;
    }

    const std::string& status() const
    {
        return m_status;
    }

    // Sets a feature to the value in a_feature's field of its type (or executes a command).
    void set( const camera_msgs::Feature& a_feature );
    // Sets all of a_features as one change (applied together, one answer), described as a_what in the status.
    void setAll( const std::vector< camera_msgs::Feature >& a_features, const std::string& a_what );
    void setAuto( const camera_msgs::Feature& a_feature, bool a_isAuto );

protected:
    void receive( const camera_msgs::CameraList& a_msg ) override;
    void receive( const camera_msgs::Features& a_msg ) override;

private:
    using Clock = std::chrono::steady_clock;

    uint32_t nextRequestId();
    bool ours( uint32_t a_requestId ) const;
    void requestFeatures( bool a_volatileOnly );
    void send( camera_msgs::SetFeature& a_msg, const std::string& a_what );
    void rebuildCameras();
    // Selects the wanted camera when it is known.
    void selectWanted();

    // The last list of each interface, and when it came.
    struct Interface
    {
        camera_msgs::CameraList m_list;
        Clock::time_point m_seen;
    };

    std::map< std::string, Interface > m_interfaces;
    std::vector< camera_msgs::CameraEntry > m_cameras;
    std::string m_selected;
    // Wanted by stream (from the viewer), until a camera writes it.
    std::string m_wantedStream;
    uint32_t m_wantedImage = 0;
    std::vector< camera_msgs::Feature > m_features;
    int m_featuresGeneration = 0;
    std::string m_status = "Waiting for SensorInterface...";

    uint32_t m_firstRequestId = 0;
    uint32_t m_requestId = 0;
    std::map< uint32_t, std::string > m_pending;
    Clock::time_point m_lastList{};
    Clock::time_point m_lastValues{};
};

#endif // CAMERA_CONTROL_H
