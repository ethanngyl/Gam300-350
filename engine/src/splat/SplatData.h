/******************************************************************************
 * File:        SplatData.h
 * Project:     Genesis
 * Author(s):	Ethan Ng Yong Le    (Primary, 80%) - Created definitions
 *              Clement Ang Yang Ying   (Secondary, 20%) - Updated SplatVertex and functions
 *
 * Description:
 * This file contains the definition and declaration for various 
 *
 * Copyright 2026 DigiPen Institute of Technology Singapore.
 * All rights reserved.
 ******************************************************************************/
#pragma once

#include <glm/glm.hpp>

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <vector>

//Decoded, GPU-ready representation of a single Gaussian splat vertex.
//Source fields (per the team's .ply spec): x,y,z, scale_0..2 (log-encoded),
//rot_0..3, opacity (pre-sigmoid), f_dc_0..2, f_rest_0..44 (higher-order SH,
//kept in the model's SplatShTable, see shIndex).
struct SplatVertex {
    glm::vec3 position;
    float pointSize; //world-space splat radius, decoded from scale_0..2
    glm::vec3 color; //decoded from f_dc_0..2 (SH DC term)
    float alpha; //decoded from opacity
    float modelID;

    //Extra data for Gaussian splat mode. Point cloud mode only uses pointSize.
    glm::vec3 scale; //per-axis Gaussian std-dev (world units), decoded from scale_0..2
    glm::vec4 rotation; //normalized orientation quaternion stored as (w, x, y, z), from rot_0..3

    //Row of this splat's view-dependent colour in its model's SplatShTable, -1 = none (base colour only).
    //A float so the web build can read it straight from the splat texture; rows stay exact up to 2^24.
    //Copying or filtering splats keeps it valid, because a model's table never changes.
    float shIndex = -1.0f;
    float shPad[3] = { 0.0f, 0.0f, 0.0f }; //Keeps the struct a whole number of RGBA texels (web build)
};

//Higher-order spherical harmonics (f_rest_*) of one loaded .ply: how each splat's colour changes with
//the viewing direction (shine, reflections). Kept apart from SplatVertex so splats without it stay small.
//Each row holds 15 RGB coefficients (degree 3) as half floats, padded to 48 values = 12 RGBA16F texels,
//in the order coefficient-major (c1.rgb, c2.rgb, ...). Lower degrees leave the unused coefficients 0.
//Immutable once loaded: models share it by pointer and splats point into it with shIndex.
struct SplatShTable {
    static constexpr int kHalfsPerRow = 48;
    static constexpr int kTexelsPerRow = kHalfsPerRow / 4;
    int degree = 0; //1..3
    std::vector<uint16_t> halfs; //rows * kHalfsPerRow
    size_t Rows() const { return halfs.size() / kHalfsPerRow; }
};

namespace splat_decode {

constexpr float kShC0 = 0.28209479177387814f;

inline float decodeScale(float logScale) {
    return std::exp(logScale);
}

//rot_0..3 are stored as (w, x, y, z) but are not guaranteed to be unit length, so normalize before use. Zero quaternion uses identity matrix
inline glm::vec4 decodeRotation(float w, float x, float y, float z) {
    float len = std::sqrt(w * w + x * x + y * y + z * z);
    if (len < 1e-8f) return glm::vec4(1.0f, 0.0f, 0.0f, 0.0f);
    return glm::vec4(w, x, y, z) / len;
}

inline float decodeOpacity(float rawOpacity) {
    return 1.0f / (1.0f + std::exp(-rawOpacity));
}

inline glm::vec3 decodeColor(float fDc0, float fDc1, float fDc2) {
    return glm::vec3(
        0.5f + kShC0 * fDc0,
        0.5f + kShC0 * fDc1,
        0.5f + kShC0 * fDc2);
}

} // namespace splat_decode
