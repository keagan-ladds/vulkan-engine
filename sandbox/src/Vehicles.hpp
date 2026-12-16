#pragma once

// =============================================================================
// Vehicles - what makes a ve::Vehicle drivable by the player.
//
// A DriveSeat next to the Vehicle (and its Rigidbody chassis) offers "Drive"
// to the player's Interactor; using it hands the vehicle to the player
// (Player::enterVehicle): W / S throttle and brake, A / D steer, Space the
// hand brake, the mouse swings the chase camera, E gets out. Unattended, the
// seat holds the hand brake on so a parked vehicle stays put.
// =============================================================================

#include <ve/scene/GameObject.hpp>

#include <glm/glm.hpp>

#include <string>
#include <vector>

namespace ve {
class Vehicle;
}

namespace savanna {

/// A vehicle's driver seat: put it on the object with the ve::Vehicle.
class DriveSeat : public ve::Component {
public:
    /// Where the driver steps out, in the vehicle's space (m; +x is its right,
    /// -z its front). Tried first, then mirrored to the other side.
    glm::vec3 exitOffset{1.6f, 0.0f, -0.3f};
    /// The point the chase camera looks at, in the vehicle's space (m).
    glm::vec3 cameraTarget{0.0f, 1.3f, 0.0f};
    float cameraDistance = 6.0f; ///< How far behind the target the chase camera sits (m).
    float cameraHeight = 1.4f;   ///< How far above the target the chase camera sits (m).
    float reach = 3.5f;          ///< How close (m from the eye) the player must be to get in.

    /// The Vehicle beside it (null if it has none).
    ve::Vehicle* vehicle() const;
    /// Whether someone is driving it.
    bool occupied() const { return m_occupied; }
    /// Player::enterVehicle / exitVehicle say so; unoccupied, the hand brake goes on.
    void setOccupied(bool occupied);

    void start() override;

private:
    bool m_occupied = false;
};

/// Test hook (SAVANNA_DRIVE=<script>, SAVANNA_RECORD=<folder>): puts the
/// player in the DriveSeat nearest it and drives a script of segments
/// "seconds:throttle:steering[:handBrake]" separated by ';' (e.g.
/// "1:0.5:0;3:0.4:0.8;1.5:-1:0"), logging the vehicle's path; with
/// SAVANNA_RECORD every frame from getting in is written there as
/// frame_NNNN.png (use VE_FIXED_DT for a steady frame rate). Quits when the
/// script ends.
class DriveDemo : public ve::GameObject {
public:
    DriveDemo(const std::string& script, std::string recordFolder);
    void update(float dt) override;

private:
    struct Segment {
        float seconds = 0.0f, throttle = 0.0f, steering = 0.0f, handBrake = 0.0f;
    };
    std::vector<Segment> m_script;
    std::string m_record;
    float m_t = 0.0f, m_driveT = 0.0f, m_logT = 0.0f;
    int m_frame = 0;
    bool m_driving = false;
};

} // namespace savanna
