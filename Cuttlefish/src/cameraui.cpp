// The settings of SensorInterface's cameras as a Cuttlefish panel: draws CameraControl's generic features
// (camera_msgs.proto), grouped by category, and turns clicks into its commands. Works for any camera SensorInterface
// describes this way (ZWO ASI, Aravis/GenICam, ...).

#include "cameraui.h"

#include <algorithm>
#include <cfloat>
#include <cmath>
#include <cstdio>
#include <imgui.h>
#include <imgui_stdlib.h>
#include <map>
#include <set>
#include <string>

// What the panel keeps between frames: the fields being edited.
struct CameraPanel::Ui
{
    int m_featuresGeneration = -1;
    int m_level = camera_msgs::BEGINNER;
    // Values typed into fields, while they are being edited.
    std::map< std::string, camera_msgs::Feature > m_edits;
    std::set< std::string > m_editing;
    // A change waiting for confirmation.
    bool m_confirmOpen = false;
    camera_msgs::Feature m_confirm;
};

namespace
{
    std::string unitSuffix( const camera_msgs::Feature& a_feature )
    {
        return a_feature.unit().empty() ? "" : " " + a_feature.unit();
    }

    std::string floatFormat( const camera_msgs::Feature& a_feature )
    {
        // Escaped for ImGui's printf-style formats.
        std::string unit = unitSuffix( a_feature );
        for( std::size_t at = unit.find( '%' ); at != std::string::npos; at = unit.find( '%', at + 2 ) )
        {
            unit.insert( at, "%" );
        }

        if( a_feature.float_precision() >= 0 && a_feature.float_precision() < 10 )
        {
            return "%." + std::to_string( a_feature.float_precision() ) + "f" + unit;
        }

        return "%g" + unit;
    }

    std::string intFormat( const camera_msgs::Feature& a_feature )
    {
        std::string unit = unitSuffix( a_feature );
        for( std::size_t at = unit.find( '%' ); at != std::string::npos; at = unit.find( '%', at + 2 ) )
        {
            unit.insert( at, "%" );
        }

        return "%lld" + unit;
    }

    std::string valueText( const camera_msgs::Feature& a_feature )
    {
        char text[ 256 ];
        switch( a_feature.type() )
        {
            case camera_msgs::INTEGER:
                std::snprintf( text, sizeof( text ), "%lld%s", static_cast< long long >( a_feature.int_value() ), unitSuffix( a_feature ).c_str() );
                return text;
            case camera_msgs::FLOAT:
                std::snprintf( text, sizeof( text ), floatFormat( a_feature ).c_str(), a_feature.float_value() );
                // The format had its % doubled for ImGui.
                return std::string( text );
            case camera_msgs::BOOLEAN:
                return a_feature.bool_value() ? "on" : "off";
            case camera_msgs::ENUMERATION:
                for( const camera_msgs::EnumEntry& entry : a_feature.entries() )
                {
                    if( entry.name() == a_feature.string_value() )
                    {
                        return entry.display_name();
                    }
                }

                return a_feature.string_value();
            default:
                return a_feature.string_value();
        }
    }

    std::string rangeText( const camera_msgs::Feature& a_feature )
    {
        char text[ 256 ] = "";
        if( a_feature.type() == camera_msgs::INTEGER && a_feature.int_min() > INT64_MIN && a_feature.int_max() < INT64_MAX )
        {
            std::snprintf( text, sizeof( text ), "%lld ... %lld%s%s", static_cast< long long >( a_feature.int_min() ),
                           static_cast< long long >( a_feature.int_max() ), unitSuffix( a_feature ).c_str(),
                           a_feature.int_increment() > 1 ? ( ", step " + std::to_string( a_feature.int_increment() ) ).c_str() : "" );
        }
        else if( a_feature.type() == camera_msgs::FLOAT && a_feature.float_min() > -1e299 && a_feature.float_max() < 1e299 )
        {
            std::snprintf( text, sizeof( text ), "%g ... %g%s", a_feature.float_min(), a_feature.float_max(), unitSuffix( a_feature ).c_str() );
        }

        return text;
    }

    int64_t fitInteger( const camera_msgs::Feature& a_feature, int64_t a_value )
    {
        int64_t value = std::clamp( a_value, a_feature.int_min(), a_feature.int_max() );
        const int64_t increment = a_feature.int_increment();
        if( increment > 1 && a_feature.int_min() > INT64_MIN )
        {
            value = a_feature.int_min() + ( value - a_feature.int_min() ) / increment * increment;
        }

        return value;
    }

    // The step of a float's - and + buttons: its increment, or a tenth of the value's magnitude.
    double floatStep( const camera_msgs::Feature& a_feature, double a_value )
    {
        if( a_feature.float_increment() > 0 )
        {
            return a_feature.float_increment();
        }

        const double magnitude = std::fabs( a_value );
        return magnitude > 0 ? std::pow( 10.0, std::floor( std::log10( magnitude ) ) - 1 ) : 1.0;
    }

    // Sends a change, asking first for features that want it confirmed.
    void change( CameraControl& a_control, CameraPanel::Ui& a_ui, const camera_msgs::Feature& a_feature )
    {
        if( a_feature.confirm() )
        {
            a_ui.m_confirm = a_feature;
            a_ui.m_confirmOpen = true;
            return;
        }

        a_control.set( a_feature );
    }

    // - and + buttons after a field; returns -1, 0 or 1.
    int stepButtons( bool a_canDown, bool a_canUp )
    {
        const float width = ImGui::GetFrameHeight();
        const float spacing = ImGui::GetStyle().ItemInnerSpacing.x;
        int step = 0;
        ImGui::SameLine( 0, spacing );
        ImGui::BeginDisabled( !a_canDown );
        if( ImGui::Button( "-", ImVec2( width, 0 ) ) )
        {
            step = -1;
        }

        ImGui::EndDisabled();
        ImGui::SameLine( 0, spacing );
        ImGui::BeginDisabled( !a_canUp );
        if( ImGui::Button( "+", ImVec2( width, 0 ) ) )
        {
            step = 1;
        }

        ImGui::EndDisabled();
        return step;
    }

    float fieldWidth()
    {
        return std::max( 1.0f, ImGui::GetContentRegionAvail().x - 2 * ( ImGui::GetFrameHeight() + ImGui::GetStyle().ItemInnerSpacing.x ) );
    }

    void drawValue( CameraControl& a_control, CameraPanel::Ui& a_ui, const camera_msgs::Feature& a_feature )
    {
        const std::string& name = a_feature.name();
        ImGui::SetNextItemWidth( -FLT_MIN );
        if( !a_feature.writable() && a_feature.type() != camera_msgs::COMMAND )
        {
            ImGui::AlignTextToFramePadding();
            ImGui::TextUnformatted( a_feature.readable() ? valueText( a_feature ).c_str() : "" );
            return;
        }

        // A field being edited keeps what is typed; otherwise it shows the reported value.
        camera_msgs::Feature& edit = a_ui.m_edits[ name ];
        if( !a_ui.m_editing.count( name ) )
        {
            edit = a_feature;
        }

        bool send = false;
        switch( a_feature.type() )
        {
            case camera_msgs::INTEGER:
            {
                int64_t value = edit.int_value();
                ImGui::SetNextItemWidth( fieldWidth() );
                ImGui::InputScalar( "##value", ImGuiDataType_S64, &value, nullptr, nullptr, intFormat( a_feature ).c_str() );
                edit.set_int_value( value );
                send = ImGui::IsItemDeactivatedAfterEdit();
                const bool active = ImGui::IsItemActive();
                // Ctrl: ten steps.
                const int64_t step = std::max< int64_t >( 1, a_feature.int_increment() ) * ( ImGui::GetIO().KeyCtrl ? 10 : 1 );
                if( const int direction = stepButtons( a_feature.int_value() > a_feature.int_min(), a_feature.int_value() < a_feature.int_max() ) )
                {
                    edit.set_int_value( a_feature.int_value() + direction * step );
                    send = true;
                }

                if( active )
                {
                    a_ui.m_editing.insert( name );
                }
                else
                {
                    a_ui.m_editing.erase( name );
                }

                if( send )
                {
                    edit.set_int_value( fitInteger( a_feature, edit.int_value() ) );
                }

                break;
            }

            case camera_msgs::FLOAT:
            {
                double value = edit.float_value();
                ImGui::SetNextItemWidth( fieldWidth() );
                ImGui::InputDouble( "##value", &value, 0.0, 0.0, floatFormat( a_feature ).c_str() );
                edit.set_float_value( value );
                send = ImGui::IsItemDeactivatedAfterEdit();
                const bool active = ImGui::IsItemActive();
                const double step = floatStep( a_feature, a_feature.float_value() ) * ( ImGui::GetIO().KeyCtrl ? 10 : 1 );
                if( const int direction =
                        stepButtons( a_feature.float_value() > a_feature.float_min(), a_feature.float_value() < a_feature.float_max() ) )
                {
                    edit.set_float_value( a_feature.float_value() + direction * step );
                    send = true;
                }

                if( active )
                {
                    a_ui.m_editing.insert( name );
                }
                else
                {
                    a_ui.m_editing.erase( name );
                }

                if( send )
                {
                    edit.set_float_value( std::clamp( edit.float_value(), a_feature.float_min(), a_feature.float_max() ) );
                }

                break;
            }

            case camera_msgs::BOOLEAN:
                if( a_feature.momentary() )
                {
                    // On while held.
                    ImGui::Button( a_feature.display_name().c_str(), ImVec2( -FLT_MIN, 0 ) );
                    if( ImGui::IsItemActivated() || ImGui::IsItemDeactivated() )
                    {
                        edit.set_bool_value( ImGui::IsItemActivated() );
                        a_control.set( edit );
                    }
                }
                else
                {
                    bool on = a_feature.bool_value();
                    if( ImGui::Checkbox( "##value", &on ) )
                    {
                        edit.set_bool_value( on );
                        send = true;
                    }
                }

                break;
            case camera_msgs::ENUMERATION:
                if( ImGui::BeginCombo( "##value", valueText( a_feature ).c_str() ) )
                {
                    for( const camera_msgs::EnumEntry& entry : a_feature.entries() )
                    {
                        if( ImGui::Selectable( entry.display_name().c_str(), entry.name() == a_feature.string_value() ) )
                        {
                            edit.set_string_value( entry.name() );
                            send = true;
                        }

                        if( entry.display_name() != entry.name() )
                        {
                            ImGui::SetItemTooltip( "%s", entry.name().c_str() );
                        }
                    }

                    ImGui::EndCombo();
                }

                break;
            case camera_msgs::COMMAND:
                send = ImGui::Button( a_feature.display_name().c_str(), ImVec2( -FLT_MIN, 0 ) );
                break;
            case camera_msgs::STRING:
            {
                std::string value = edit.string_value();
                ImGui::InputText( "##value", &value );
                edit.set_string_value( value );
                send = ImGui::IsItemDeactivatedAfterEdit();
                if( ImGui::IsItemActive() )
                {
                    a_ui.m_editing.insert( name );
                }
                else
                {
                    a_ui.m_editing.erase( name );
                }

                break;
            }

            default:
                break;
        }

        if( send )
        {
            change( a_control, a_ui, edit );
        }
    }

    void drawConfirmation( CameraControl& a_control, CameraPanel::Ui& a_ui )
    {
        if( a_ui.m_confirmOpen )
        {
            ImGui::OpenPopup( "Confirm change" );
            a_ui.m_confirmOpen = false;
        }

        if( ImGui::BeginPopupModal( "Confirm change", nullptr, ImGuiWindowFlags_AlwaysAutoResize ) )
        {
            ImGui::Text( "Change %s to %s?", a_ui.m_confirm.display_name().c_str(), valueText( a_ui.m_confirm ).c_str() );
            ImGui::PushTextWrapPos( 400.0f * ImGui::GetStyle().FontScaleDpi );
            ImGui::TextDisabled( "%s", a_ui.m_confirm.description().c_str() );
            ImGui::PopTextWrapPos();
            if( ImGui::Button( "Yes" ) )
            {
                a_control.set( a_ui.m_confirm );
                ImGui::CloseCurrentPopup();
            }

            ImGui::SameLine();
            if( ImGui::Button( "No" ) || ImGui::IsKeyPressed( ImGuiKey_Escape ) )
            {
                ImGui::CloseCurrentPopup();
            }

            ImGui::EndPopup();
        }
    }
}

CameraPanel::CameraPanel()
    : m_ui( std::make_unique< Ui >() )
{
}

CameraPanel::~CameraPanel() = default;

bool CameraPanel::draw( CameraControl& a_control )
{
    Ui& ui = *m_ui;
    if( ui.m_featuresGeneration != a_control.featuresGeneration() )
    {
        ui.m_featuresGeneration = a_control.featuresGeneration();
        ui.m_edits.clear();
        ui.m_editing.clear();
    }

    // The camera, of any SensorInterface.
    bool picked = false;
    const camera_msgs::CameraEntry* camera = a_control.camera();
    auto label = []( const camera_msgs::CameraEntry& a_entry )
    {
        return a_entry.name() + " (" + a_entry.interface() + ")";
    };

    ImGui::SetNextItemWidth( -FLT_MIN );
    if( ImGui::BeginCombo( "##camera", camera ? label( *camera ).c_str() : "No camera" ) )
    {
        for( const camera_msgs::CameraEntry& entry : a_control.cameras() )
        {
            if( ImGui::Selectable( label( entry ).c_str(), camera && entry.camera() == camera->camera() ) )
            {
                a_control.select( entry.camera() );
                picked = true;
            }
        }

        ImGui::EndCombo();
    }

    ImGui::SetItemTooltip( "Choosing a camera also shows its stream" );
    if( camera )
    {
        ImGui::PushTextWrapPos( 0.0f );
        ImGui::TextDisabled( "%s%s%s, stream %s, image %u", camera->model().c_str(), camera->serial_number().empty() ? "" : ", serial ",
                             camera->serial_number().c_str(), camera->stream_name().c_str(), camera->image_index() );
        ImGui::PopTextWrapPos();
    }

    ImGui::PushTextWrapPos( 0.0f );
    ImGui::TextUnformatted( a_control.status().c_str() );
    ImGui::PopTextWrapPos();
    if( a_control.features().empty() )
    {
        return picked;
    }

    static const char* const levels[] = { "Beginner", "Expert", "Guru" };
    ImGui::SetNextItemWidth( 140.0f * ImGui::GetStyle().FontScaleDpi );
    ImGui::Combo( "Level", &ui.m_level, levels, 3 );
    ImGui::SetItemTooltip( "Which settings to show; hover a name for its description and range" );

    // The categories in the order the camera gives them.
    std::vector< std::string > categories;
    for( const camera_msgs::Feature& feature : a_control.features() )
    {
        if( feature.visibility() <= ui.m_level && std::find( categories.begin(), categories.end(), feature.category() ) == categories.end() )
        {
            categories.push_back( feature.category() );
        }
    }

    for( std::size_t index = 0; index < categories.size(); index++ )
    {
        const std::string& category = categories[ index ];
        if( !ImGui::CollapsingHeader( category.c_str(), index < 3 ? ImGuiTreeNodeFlags_DefaultOpen : 0 ) )
        {
            continue;
        }

        if( !ImGui::BeginTable( category.c_str(), 3, ImGuiTableFlags_RowBg | ImGuiTableFlags_SizingFixedFit | ImGuiTableFlags_PadOuterX ) )
        {
            continue;
        }

        ImGui::TableSetupColumn( "Name", ImGuiTableColumnFlags_WidthFixed, 170.0f * ImGui::GetStyle().FontScaleDpi );
        ImGui::TableSetupColumn( "Value", ImGuiTableColumnFlags_WidthStretch );
        ImGui::TableSetupColumn( "Auto" );
        for( const camera_msgs::Feature& feature : a_control.features() )
        {
            if( feature.category() != category || feature.visibility() > ui.m_level )
            {
                continue;
            }

            ImGui::PushID( feature.name().c_str() );
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            ImGui::AlignTextToFramePadding();
            ImGui::TextUnformatted( feature.display_name().c_str() );
            if( ImGui::BeginItemTooltip() )
            {
                ImGui::PushTextWrapPos( 400.0f * ImGui::GetStyle().FontScaleDpi );
                if( !feature.description().empty() )
                {
                    ImGui::TextUnformatted( feature.description().c_str() );
                }

                const std::string range = rangeText( feature );
                ImGui::TextDisabled( "%s%s%s", feature.name().c_str(), range.empty() ? "" : ": ", range.c_str() );
                if( !feature.available() )
                {
                    ImGui::TextDisabled( "Not available with the current settings" );
                }

                ImGui::PopTextWrapPos();
                ImGui::EndTooltip();
            }

            ImGui::TableNextColumn();
            ImGui::BeginDisabled( !feature.available() );
            drawValue( a_control, ui, feature );
            ImGui::TableNextColumn();
            if( feature.auto_available() )
            {
                bool automatic = feature.is_auto();
                if( ImGui::Checkbox( "Auto", &automatic ) )
                {
                    a_control.setAuto( feature, automatic );
                }
            }

            ImGui::EndDisabled();
            ImGui::PopID();
        }

        ImGui::EndTable();
    }

    drawConfirmation( a_control, ui );
    return picked;
}
