#include "cameracontrol.h"
#include <algorithm>
#include <sepia/comm2/dispatcher.h>
#include <unistd.h>

namespace
{
    // A SensorInterface whose list has not come for this long is gone (e.g. stopped).
    constexpr auto sm_interfaceTimeout = std::chrono::seconds( 5 );
}

uint32_t CameraControl::nextRequestId()
{
    // 0 means "not an answer"; start high, so the IDs differ from other clients' small ones.
    if( m_firstRequestId == 0 )
    {
        m_firstRequestId = 0x50000000u + static_cast< uint32_t >( getpid() & 0xffff ) * 0x1000u;
        m_requestId = m_firstRequestId;
    }

    return ++m_requestId;
}

bool CameraControl::ours( uint32_t a_requestId ) const
{
    return m_firstRequestId != 0 && a_requestId > m_firstRequestId && a_requestId <= m_requestId;
}

void CameraControl::poll()
{
    const auto now = Clock::now();
    if( now - m_lastList >= std::chrono::seconds( 2 ) )
    {
        m_lastList = now;
        camera_msgs::RequestCameraList msg;
        msg.set_request_id( nextRequestId() );
        sepia::comm2::Dispatcher< camera_msgs::RequestCameraList >::send( &msg );

        bool changed = false;
        for( auto it = m_interfaces.begin(); it != m_interfaces.end(); )
        {
            if( now - it->second.m_seen > sm_interfaceTimeout )
            {
                it = m_interfaces.erase( it );
                changed = true;
            }
            else
            {
                ++it;
            }
        }

        if( changed )
        {
            rebuildCameras();
        }
    }

    if( camera() && now - m_lastValues >= std::chrono::seconds( 1 ) )
    {
        m_lastValues = now;
        requestFeatures( !m_features.empty() );
    }
}

void CameraControl::requestFeatures( bool a_volatileOnly )
{
    camera_msgs::RequestFeatures msg;
    msg.set_request_id( nextRequestId() );
    msg.set_camera( m_selected );
    msg.set_volatile_only( a_volatileOnly );
    sepia::comm2::Dispatcher< camera_msgs::RequestFeatures >::send( &msg );
}

const camera_msgs::CameraEntry* CameraControl::camera() const
{
    for( const camera_msgs::CameraEntry& entry : m_cameras )
    {
        if( entry.camera() == m_selected )
        {
            return &entry;
        }
    }

    return nullptr;
}

void CameraControl::select( const std::string& a_camera )
{
    if( a_camera == m_selected && !m_features.empty() )
    {
        return;
    }

    m_selected = a_camera;
    m_features.clear();
    m_featuresGeneration++;
    m_pending.clear();
    if( camera() )
    {
        m_status = "Reading the settings of " + camera()->name() + "...";
        m_lastValues = Clock::now();
        requestFeatures( false );
    }
}

bool CameraControl::selectStream( const std::string& a_streamName, uint32_t a_imageIndex )
{
    m_wantedStream = a_streamName;
    m_wantedImage = a_imageIndex;
    for( const camera_msgs::CameraEntry& entry : m_cameras )
    {
        if( entry.stream_name() == a_streamName && entry.image_index() == a_imageIndex )
        {
            m_wantedStream.clear();
            select( entry.camera() );
            return true;
        }
    }

    return false;
}

void CameraControl::selectWanted()
{
    if( !m_wantedStream.empty() && selectStream( m_wantedStream, m_wantedImage ) )
    {
        return;
    }

    if( !camera() && !m_cameras.empty() && m_wantedStream.empty() )
    {
        select( m_cameras.front().camera() );
    }
}

void CameraControl::rebuildCameras()
{
    m_cameras.clear();
    for( const auto& [ name, interface ] : m_interfaces )
    {
        m_cameras.insert( m_cameras.end(), interface.m_list.cameras().begin(), interface.m_list.cameras().end() );
    }

    if( !m_selected.empty() && !camera() )
    {
        // Its SensorInterface is gone: select it again when it is back.
        m_features.clear();
        m_featuresGeneration++;
        m_status = "Lost the camera; waiting for its SensorInterface...";
    }

    if( m_cameras.empty() )
    {
        m_status = "Waiting for SensorInterface...";
    }
}

void CameraControl::receive( const camera_msgs::CameraList& a_msg )
{
    // Answers to other clients' requests are as good as answers to ours.
    const bool isNew = !m_interfaces.count( a_msg.interface() );
    Interface& interface = m_interfaces[ a_msg.interface() ];
    const bool changed = isNew || interface.m_list.SerializeAsString() != a_msg.SerializeAsString();
    interface.m_list = a_msg;
    interface.m_list.set_request_id( 0 );
    interface.m_seen = Clock::now();
    if( !changed )
    {
        return;
    }

    rebuildCameras();
    if( !m_selected.empty() && camera() && m_features.empty() )
    {
        // Back after a restart.
        const std::string selected = m_selected;
        m_selected.clear();
        select( selected );
    }

    selectWanted();
}

void CameraControl::receive( const camera_msgs::Features& a_msg )
{
    if( a_msg.camera() != m_selected )
    {
        return;
    }

    auto pending = m_pending.find( a_msg.request_id() );
    if( pending != m_pending.end() )
    {
        m_status = a_msg.error().empty() ? pending->second + ": done." : pending->second + ": " + a_msg.error();
        m_pending.erase( pending );
    }
    else if( ours( a_msg.request_id() ) && !a_msg.error().empty() )
    {
        m_status = a_msg.error();
    }

    if( a_msg.complete() )
    {
        if( m_features.empty() && a_msg.features_size() > 0 && camera() )
        {
            m_status = "Settings of " + camera()->name() + ".";
        }

        m_features.assign( a_msg.features().begin(), a_msg.features().end() );
        return;
    }

    for( const camera_msgs::Feature& update : a_msg.features() )
    {
        for( camera_msgs::Feature& feature : m_features )
        {
            if( feature.name() == update.name() )
            {
                feature = update;
            }
        }
    }
}

void CameraControl::send( camera_msgs::SetFeature& a_msg, const std::string& a_what )
{
    a_msg.set_request_id( nextRequestId() );
    a_msg.set_camera( m_selected );
    m_pending[ a_msg.request_id() ] = a_what;
    sepia::comm2::Dispatcher< camera_msgs::SetFeature >::send( &a_msg );
}

void CameraControl::set( const camera_msgs::Feature& a_feature )
{
    camera_msgs::SetFeature msg;
    msg.set_name( a_feature.name() );
    msg.set_int_value( a_feature.int_value() );
    msg.set_float_value( a_feature.float_value() );
    msg.set_bool_value( a_feature.bool_value() );
    msg.set_string_value( a_feature.string_value() );
    send( msg, a_feature.display_name() );
}

void CameraControl::setAll( const std::vector< camera_msgs::Feature >& a_features, const std::string& a_what )
{
    if( a_features.empty() )
    {
        return;
    }

    camera_msgs::SetFeatures msg;
    for( const camera_msgs::Feature& feature : a_features )
    {
        camera_msgs::SetFeature* set = msg.add_features();
        set->set_name( feature.name() );
        set->set_int_value( feature.int_value() );
        set->set_float_value( feature.float_value() );
        set->set_bool_value( feature.bool_value() );
        set->set_string_value( feature.string_value() );
    }

    msg.set_request_id( nextRequestId() );
    msg.set_camera( m_selected );
    m_pending[ msg.request_id() ] = a_what;
    sepia::comm2::Dispatcher< camera_msgs::SetFeatures >::send( &msg );
}

void CameraControl::setAuto( const camera_msgs::Feature& a_feature, bool a_isAuto )
{
    camera_msgs::SetFeature msg;
    msg.set_name( a_feature.name() );
    msg.set_set_auto( true );
    msg.set_is_auto( a_isAuto );
    send( msg, a_feature.display_name() + ( a_isAuto ? " auto" : " manual" ) );
}
