#pragma once

// =============================================================================
// Vehicles - what makes a ve::Vehicle drivable by the player.
//
// A DriveSeat next to the Vehicle (and its Rigidbody chassis) offers "Drive"
// to the player's Interactor; using it hands the vehicle to the player
// (Player::enterVehicle): W / S throttle and brake, A / D steer, Space the
// hand brake, the mouse swings the chase camera, E gets out. Unattended, the
// seat holds the hand brake on so a parked vehicle stays put.
//
// NPCs (ai/Driving.hpp) take its seats too: board() the driver's or a
// passenger's, leave() when they get out; they sit at driverSeat and
// passengerSeats.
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
    /// Where an NPC driver sits, in the vehicle's space (m): its body's origin (the feet when standing).
    glm::vec3 driverSeat{0.4f, -0.05f, 0.1f};
    /// Where NPC passengers sit, in the vehicle's space (m), filled in order.
    std::vector<glm::vec3> passengerSeats{{-0.4f, -0.05f, 0.1f}, {0.4f, 0.0f, 1.05f}, {-0.4f, 0.0f, 1.05f}};

    /// The Vehicle beside it (null if it has none).
    ve::Vehicle* vehicle() const;
    /// Whether someone is driving it.
    bool occupied() const { return m_occupied; }
    /// Player::enterVehicle / exitVehicle say so; unoccupied, the hand brake goes on.
    void setOccupied(bool occupied);

    /// Seats NPC `id` (a GameObject id): at the wheel if `driver` (returns 0; the
    /// seat must be free), else in the first free passenger seat (returns 1..).
    /// Returns -1 if there is no place.
    int board(uint64_t id, bool driver);
    /// NPC `id` gets out (from the wheel: the seat is free, the hand brake on).
    void leave(uint64_t id);
    /// The NPC at the wheel (0: none, or the player).
    uint64_t driverId() const { return m_driver; }
    /// The NPCs in passenger seats (0 for an empty seat), in passengerSeats' order.
    const std::vector<uint64_t>& passengers() const { return m_passengers; }
    /// Passenger seats free.
    int freePassengerSeats() const;
    /// Seat `seat`'s place in the vehicle's space (0 = the driver's, 1.. passengers).
    glm::vec3 seatPosition(int seat) const;

    void start() override;

private:
    bool m_occupied = false;
    uint64_t m_driver = 0;
    std::vector<uint64_t> m_passengers;
};

/// Test hook (SAVANNA_DRIVE=<script>, SAVANNA_RECORD=<folder>): puts the
/// player in the DriveSeat nearest it and drives a script of segments
/// "seconds:throttle:steering[:handBrake]" separated by ';' (e.g.
/// "1:0.5:0;3:0.4:0.8;1.5:-1:0"), logging the vehicle's path; with
/// "road:<name>[:<m/s>]" instead of a script follows the TerrainSpline of that
/// name from its nearer end, where it puts the vehicle, to the other (at 12 m/s if not said, slower in
/// bends) and reports how that went: time, how far off the road, how far it leant. With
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
    /// Steers along the road. False when it is done (or can't be).
    bool followRoad(DriveSeat& seat, float dt, glm::vec3& ask);

    std::vector<Segment> m_script;
    std::string m_road;          ///< the road to follow; empty = the script
    float m_roadSpeed = 12.0f;   ///< m/s
    float m_along = -1.0f;       ///< metres along the road so far (-1 = not begun)
    bool m_backwards = false;    ///< from the road's end to its start
    float m_stuck = 0.0f;        ///< seconds without moving
    float m_furthestOff = 0.0f, m_mostLean = 0.0f, m_deepest = 0.0f; ///< for the report (m, degrees, m of water)
    glm::vec3 m_offAt{0.0f}, m_leanAt{0.0f};                         ///< where
    std::string m_record;
    float m_t = 0.0f, m_driveT = 0.0f, m_logT = 0.0f;
    int m_frame = 0;
    bool m_driving = false;
};

} // namespace savanna
