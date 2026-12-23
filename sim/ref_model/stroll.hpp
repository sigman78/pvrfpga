// Somebody walking through the level of `halls`: where the body goes, and where the eyes are because of it. For the scene
// `stroll`, a walk in a closed loop whose seed is the frame.
#pragma once
#include <vector>

#include "halls.hpp"

namespace pvr {

class Stroller {
public:
    Stroller();
    void step(double seconds);                 // along the loop, looking around
    HallsEye eye() const;
    double x() const { return px; }
    double z() const { return pz; }
    double heading() const { return yaw; }     // where the head looks, without what the steps add
    int round() const { return rounds; }       // how often the loop has been walked to its end

private:
    double px, pz, vx = 0, vz = 0;             // the body
    double yaw, pitch = 0, yaw_speed = 0, pitch_speed = 0;   // the head
    double stride = 0, effort = 0, lean = 0, time = 0;       // steps taken; 0 standing .. 1 walking; degrees; seconds
    std::vector<int> way;                      // the cells to go through, the last one the first of the loop
    size_t next = 1;
    int rounds = 0, glance_cell = -1;
    int jump_cell = -1;                        // where the last jump was
    double crouch = 0, jump_speed = 0;         // seconds until the feet leave the floor, 0 none; how fast they will
    bool in_air = false;
    double feet = 0, feet_speed = 0;           // above the floor
    double knees = 0, knees_speed = 0;         // what they give, below 0 bent
    double tilt = 0;                           // of the head in a jump, degrees
    double glance_until = 0, glance_yaw = 0, glance_pitch = 0, stand_until = 0, stood_at = -1e9;

    void move(double seconds, double want_x, double want_z, double slowness);
    void jump(double seconds);
    void turn_head(double seconds, double to_yaw, double to_pitch, double quickness);
};

inline constexpr double STROLL_NEAR = 8;       // the near plane: nothing comes nearer than 13 units to the eyes
bool stroll_free(double x, double z);          // room for the body there

// The loop once, a frame every 60th of a second; the last frame is followed by the first.
const std::vector<HallsEye>& stroll_film();

}  // namespace pvr
