#ifndef CAMERA_UI_H
#define CAMERA_UI_H
#include "cameracontrol.h"
#include <memory>

// The camera settings panel: draws CameraControl's generic features into the current ImGui window.
class CameraPanel
{
public:
    CameraPanel();
    ~CameraPanel();

    // Returns true when the user picked another camera (so the viewer can show its stream).
    bool draw( CameraControl& a_control );

    // The fields being edited; internal.
    struct Ui;

private:
    std::unique_ptr< Ui > m_ui;
};

#endif // CAMERA_UI_H
