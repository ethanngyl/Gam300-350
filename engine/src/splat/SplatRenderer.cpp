/******************************************************************************
 * File:        SplatRenderer.cpp
 * Project:     Genesis
 * Author(s):	Clement Ang Yang Ying   (Primary, 90%) - Transformed class to manage models and drawing them
 *              Ethan Ng Yong Le    (Secondary, 10%) - Created base class and shader
 *
 * Description:
 * This file contains the definition for the class SplatRenderer
 * This class stores the model data class and renders them
 * It also calls translate on them when required
 *
 * Copyright 2026 DigiPen Institute of Technology Singapore.
 * All rights reserved.
 ******************************************************************************/
#include "SplatRenderer.h"
#include "CropBox.h"

#ifdef CODEFINE_GLES
#include <GLES3/gl3.h>
#else
#include <GL/glew.h>
#endif

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <limits>
#include <filesystem>
#include <numeric>
#include <iostream>
#include <string>

namespace {

const char* kVertexShaderSrc = R"(
#version 330 core
layout(location = 0) in vec3 aPosition;
layout(location = 1) in float aPointSize;
layout(location = 2) in vec3 aColor;
layout(location = 3) in float aAlpha;
layout(location = 4) in float aModelId;

uniform mat4 uViewProj;
uniform float uPixelsPerUnit;
uniform mat4 uModelTransforms[32]; //Must match SplatRenderer::kMaxModels
//Live preview of a crop box drag: the selected splats of model uRegionModel are moved
uniform int uRegionModel;    // -1 = off
uniform mat4 uRegionDelta;   // world-space move applied to the splat position
uniform mat4 uRegionLinear;  // rotation * average scale of that move, applied to the splat's shape

out vec3 vColor;
out float vAlpha;

void main() {
    mat4 model = uModelTransforms[int(aModelId)];
    vec4 worldPos = model * vec4(aPosition, 1.0);
    float pointSize = aPointSize;

    //Selected splats carry +0.5 on their model id (see RebuildCombinedBuffer)
    bool selected = fract(aModelId) > 0.25;

    //Crop box drag preview
    if (selected && int(aModelId) == uRegionModel) {
        worldPos = uRegionDelta * worldPos;
        pointSize *= length(uRegionLinear[0].xyz);
    }

    vColor = selected ? mix(aColor, vec3(0.3, 1.0, 0.4), 0.4) : aColor;
    vAlpha = aAlpha;
    gl_Position = uViewProj * worldPos;
    gl_PointSize = max(pointSize * uPixelsPerUnit / gl_Position.w, 1.0);
}
)";

const char* kFragmentShaderSrc = R"(
#version 330 core
in vec3 vColor;
in float vAlpha;

out vec4 FragColor;

void main() {
    vec2 coord = gl_PointCoord * 2.0 - 1.0;
    float dist2 = dot(coord, coord);
    if (dist2 > 1.0) discard;
    float falloff = 1.0 - dist2;
    FragColor = vec4(vColor, vAlpha * falloff);
}
)";

// ---------------------------------------------------------------------------
// View-dependent colour, shared by both Gaussian vertex shaders (pasted in at the
// //@VIEW_DEPENDENT_COLOR marker, see WithViewDependentColor).
//
// Each splat's colour is a base colour (f_dc, already in its colour) plus spherical
// harmonics (f_rest): a small function of the viewing direction that makes shiny parts
// change as the camera moves. The coefficients live in uShData, 12 RGBA16F texels per
// row (SplatShTable), and the formula is the standard 3DGS one (degree 1..3).
// ---------------------------------------------------------------------------
const char* kViewDependentColorSrc = R"(
uniform sampler2D uShData;
uniform vec4 uModelCam[32]; // per model: xyz = camera position in the model's own space, w = SH degree (0 = none)

vec4 ShTexel(int i) {
    int width = textureSize(uShData, 0).x;
    return texelFetch(uShData, ivec2(i % width, i / width), 0);
}

// Colour to add to the base colour for a splat seen from the current camera
vec3 ViewDependentColor(float shIndex, int modelIndex, vec3 localPos) {
    vec4 cam = uModelCam[modelIndex];
    int degree = int(cam.w + 0.5);
    if (degree <= 0 || shIndex < 0.0) return vec3(0.0);

    // Direction from the camera to the splat. The loader flips y, the SH were trained without the flip.
    vec3 d = localPos - cam.xyz;
    float len = length(d);
    if (len < 1e-6) return vec3(0.0);
    d /= len;
    float x = d.x, y = -d.y, z = d.z;

    int b = int(shIndex + 0.5) * 12;
    vec4 t0 = ShTexel(b), t1 = ShTexel(b + 1), t2 = ShTexel(b + 2);
    vec3 c = 0.4886025119029199 * (-y * t0.xyz + z * vec3(t0.w, t1.xy) - x * vec3(t1.zw, t2.x));
    if (degree < 2) return c;

    vec4 t3 = ShTexel(b + 3), t4 = ShTexel(b + 4), t5 = ShTexel(b + 5);
    float xx = x * x, yy = y * y, zz = z * z;
    float xy = x * y, yz = y * z, xz = x * z;
    c += 1.0925484305920792 * xy * t2.yzw
       - 1.0925484305920792 * yz * t3.xyz
       + 0.31539156525252005 * (2.0 * zz - xx - yy) * vec3(t3.w, t4.xy)
       - 1.0925484305920792 * xz * vec3(t4.zw, t5.x)
       + 0.5462742152960396 * (xx - yy) * t5.yzw;
    if (degree < 3) return c;

    vec4 t6 = ShTexel(b + 6), t7 = ShTexel(b + 7), t8 = ShTexel(b + 8);
    vec4 t9 = ShTexel(b + 9), t10 = ShTexel(b + 10), t11 = ShTexel(b + 11);
    c += -0.5900435899266435 * y * (3.0 * xx - yy) * t6.xyz
       + 2.890611442640554 * xy * z * vec3(t6.w, t7.xy)
       - 0.4570457994644658 * y * (4.0 * zz - xx - yy) * vec3(t7.zw, t8.x)
       + 0.3731763325901154 * z * (2.0 * zz - 3.0 * xx - 3.0 * yy) * t8.yzw
       - 0.4570457994644658 * x * (4.0 * zz - xx - yy) * t9.xyz
       + 1.445305721320277 * z * (xx - yy) * vec3(t9.w, t10.xy)
       - 0.5900435899266435 * x * (xx - 3.0 * yy) * vec3(t10.zw, t11.x);
    return c;
}
)";

//Pastes kViewDependentColorSrc into a shader at its //@VIEW_DEPENDENT_COLOR marker
std::string WithViewDependentColor(const char* src) {
    std::string out(src);
    const std::string marker = "//@VIEW_DEPENDENT_COLOR";
    const size_t at = out.find(marker);
    if (at != std::string::npos) out.replace(at, marker.size(), kViewDependentColorSrc);
    return out;
}

//View-dependent colour texture: texels per row of the texture, and the largest shIndex a float keeps exact
constexpr size_t kShTextureWidth = 4096;
constexpr size_t kMaxShRows = size_t{ 1 } << 24;

// ---------------------------------------------------------------------------
// Gaussian splat shaders
//
// Pipeline: 
// vertex shader: projects the 3D covariance to a 2D ellipse (per splat)
// geometry shader: expands each point into a quad that bounds the ellipse
// fragment shader: evaluates the 2D Gaussian falloff per pixel
// ---------------------------------------------------------------------------

//vertex shader: projects the 3D covariance to a 2D ellipse (per splat)
const char* kGaussianVertexShaderSrc = R"(
#version 330 core
layout(location = 0) in vec3 aPosition;
layout(location = 2) in vec3 aColor;
layout(location = 3) in float aAlpha;
layout(location = 4) in float aModelId;
layout(location = 5) in vec3 aScale;    // per-axis std-dev
layout(location = 6) in vec4 aRotation; // quaternion (w, x, y, z)
layout(location = 7) in float aShIndex; // row in uShData (already offset per model), -1 = none

uniform mat4 uView;
uniform mat4 uProj;
uniform vec2 uViewport; // framebuffer size in pixels
uniform mat4 uModelTransforms[32]; //Must match SplatRenderer::kMaxModels
//Live preview of a crop box drag: the selected splats of model uRegionModel are moved
uniform int uRegionModel;    // -1 = off
uniform mat4 uRegionDelta;   // world-space move applied to the splat position
uniform mat4 uRegionLinear;  // rotation * average scale of that move, applied to the splat's shape

out vec3 vColor;
out float vAlpha;
out vec2 vAxis1;  // ellipse major axis, 1 sigma long, in NDC units
out vec2 vAxis2;  // ellipse minor axis, 1 sigma long, in NDC units
out float vValid; // 0 = splat is culled, geometry shader emits nothing

//@VIEW_DEPENDENT_COLOR

// Quaternion (w,x,y,z) -> 3x3 rotation matrix. GLSL matrices are column-major,
// so each group of three numbers below is one column.
mat3 quatToMat3(vec4 q) {
    float w = q.x, x = q.y, y = q.z, z = q.w;
    return mat3(
        1.0 - 2.0*(y*y + z*z), 2.0*(x*y + w*z),       2.0*(x*z - w*y),
        2.0*(x*y - w*z),       1.0 - 2.0*(x*x + z*z), 2.0*(y*z + w*x),
        2.0*(x*z + w*y),       2.0*(y*z - w*x),       1.0 - 2.0*(x*x + y*y));
}

void main() {
    //Selected splats carry +0.5 on their model id (see RebuildCombinedBuffer)
    bool selected = fract(aModelId) > 0.25;
    vec3 color = max(aColor + ViewDependentColor(aShIndex, int(aModelId), aPosition), 0.0);
    vColor = selected ? mix(color, vec3(0.3, 1.0, 0.4), 0.4) : color;
    vAlpha = aAlpha;
    vValid = 1.0;

    //Step 1: splat center in view space (camera looks down -z, so visible t.z < 0)
    mat4 model = uModelTransforms[int(aModelId)];
    vec4 worldPos = model * vec4(aPosition, 1.0);
    mat3 regionLinear = mat3(1.0);

    //Crop box drag preview
    if (selected && int(aModelId) == uRegionModel) {
        worldPos = uRegionDelta * worldPos;
        regionLinear = mat3(uRegionLinear);
    }
    vec4 t = uView * worldPos;

    //Cull splats behind the camera
    if (t.z > -0.01) {
        vValid = 0.0;
        vAxis1 = vec2(0.0);
        vAxis2 = vec2(0.0);
        gl_Position = vec4(0.0, 0.0, 0.0, 1.0);
        return;
    }

    vec4 clip = uProj * t;

    //Step 2: 3D covariance factor.
    //The covariance matrix (Sigma) is a 3x3 table of numbers that describes the shape of the
    //splat's fuzzy ellipsoid: how wide it is along each direction, and which way it is pointing.
    //  S = diagonal matrix of the 3 widths (scale_0..2): a blob stretched along the x, y, z axes
    //  R = rotation matrix (from the quaternion rot_0..3): turns that blob to its real orientation
    //  Sigma = R S S^T R^T  ("stretch, then rotate"), so it always describes a valid ellipsoid
    //We never build Sigma itself. We keep A = W R S, where W is the rotation part of modelView
    //(world -> view), so that Sigma(view space) = A A^T. This is cheaper, and A A^T can never
    //be an invalid (negative sized) ellipsoid, which a hand-built Sigma could be after rounding.
    mat3 S = mat3(aScale.x, 0.0, 0.0,
                  0.0, aScale.y, 0.0,
                  0.0, 0.0, aScale.z);
    mat3 A = mat3(uView) * regionLinear * mat3(model) * quatToMat3(normalize(aRotation)) * S;

    //Step 3: Jacobian of the perspective projection at the splat center.
    //Focal lengths in pixels come straight from the projection matrix.
    float fx = uProj[0][0] * uViewport.x * 0.5;
    float fy = uProj[1][1] * uViewport.y * 0.5;

    //The linearisation is only accurate near the screen center, so clamp the center to 1.3x the frustum edge to stop J exploding for off-screen splats.
    float limX = 1.3 / uProj[0][0];
    float limY = 1.3 / uProj[1][1];
    float tx = clamp(t.x / t.z, -limX, limX) * t.z;
    float ty = clamp(t.y / t.z, -limY, limY) * t.z;

    //Rows of J (2x3): u = -fx*x/z, v = -fy*y/z, differentiated w.r.t. (x,y,z)
    vec3 j0 = vec3(-fx / t.z, 0.0, fx * tx / (t.z * t.z));
    vec3 j1 = vec3(0.0, -fy / t.z, fy * ty / (t.z * t.z));

    //Step 4: squash the 3x3 covariance down to a 2x2 one (Sigma') that describes the ellipse on the screen, in pixels. J maps "a small move in 3D" to "a small move on screen",
    //so the 3D blob (A A^T) becomes the screen blob J A A^T J^T = B B^T, where B = J A (a 2x3 matrix).
    //The 2x2 result [[covA covB][covB covC]] reads as:
    //  covA = variance along screen x (how wide), covC = variance along screen y (how tall)
    //  covB = how much x and y vary together (non-zero means the ellipse is tilted)
    // (row-vector * matrix in GLSL gives row i of J*A)
    vec3 b0 = j0 * A;
    vec3 b1 = j1 * A;
    // +0.3 px on the diagonal = low-pass filter so sub-pixel splats stay visible
    float covA = dot(b0, b0) + 0.3;
    float covB = dot(b0, b1);
    float covC = dot(b1, b1) + 0.3;

    //Step 5: turn the 2x2 covariance into two ellipse axes we can draw.
    //Eigen-decomposition of [[covA covB][covB covC]] finds the two directions the ellipse is
    //stretched along (eigenvectors, perpendicular to each other) and how stretched it is along
    //each (eigenvalues = variance, so sqrt(eigenvalue) = std-dev = the 1 sigma length in pixels).
    //lambda1 is the larger (major axis), lambda2 the smaller (minor axis).
    float mid = 0.5 * (covA + covC);
    float det = covA * covC - covB * covB;
    float disc = sqrt(max(0.1, mid * mid - det));
    float lambda1 = mid + disc;
    float lambda2 = max(mid - disc, 0.01);

    vec2 v1 = (abs(covB) < 1e-6) ? vec2(1.0, 0.0) : normalize(vec2(covB, lambda1 - covA));
    vec2 v2 = vec2(-v1.y, v1.x);

    //Step 6: convert the axes from pixels to NDC.
    //NDC (Normalized Device Coordinates) is the screen mapped onto a fixed -1..+1 box in x and y,
    //whatever the window size, so it spans 2 units over the viewport: 1 pixel = 2 / size NDC units.
    vec2 pixelToNdc = 2.0 / uViewport;
    vAxis1 = sqrt(lambda1) * v1 * pixelToNdc;
    vAxis2 = sqrt(lambda2) * v2 * pixelToNdc;

    gl_Position = clip;
}
)";

//geometry shader: expands each point into a quad that bounds the ellipse
const char* kGaussianGeometryShaderSrc = R"(
#version 330 core
layout(points) in;
layout(triangle_strip, max_vertices = 4) out;

in vec3 vColor[];
in float vAlpha[];
in vec2 vAxis1[];
in vec2 vAxis2[];
in float vValid[];

out vec3 gColor;
out float gAlpha;
out vec2 gOffset; // position inside the ellipse, in units of sigma

void main() {
    //Culled by the vertex shader
    if (vValid[0] < 0.5) return;

    vec4 center = gl_in[0].gl_Position;

    //Skip splats whose center is outside the screen
    if (abs(center.x) > 1.3 * center.w || abs(center.y) > 1.3 * center.w) return;

    //Quad of +-3 sigma, which contains ~99% of the Gaussian's energy.
    //Corner order forms a valid triangle strip.
    const float kExtent = 3.0;
    const vec2 corners[4] = vec2[4](vec2(-1.0, -1.0), vec2(1.0, -1.0), vec2(-1.0, 1.0), vec2(1.0, 1.0));

    for (int i = 0; i < 4; ++i) {
        //Where this corner is, measured in sigmas along the ellipse axes, e.g. (-3, +3)
        vec2 sigmaOffset = corners[i] * kExtent;
        //NDC offset = the corner's distance from the splat center on screen, in NDC units
        //(0.1 in x = 5% of the screen width, since the full width is 2 units).
        //Walk sigmaOffset.x steps along axis 1 and sigmaOffset.y steps along axis 2 (each axis is
        //1 sigma long). It is scaled by w because gl_Position is in clip space: the GPU divides
        //by w afterwards to get NDC, so multiplying here makes that divide cancel out.
        vec2 ndcOffset = sigmaOffset.x * vAxis1[0] + sigmaOffset.y * vAxis2[0];
        gl_Position = vec4(center.xy + ndcOffset * center.w, center.z, center.w);
        gColor = vColor[0];
        gAlpha = vAlpha[0];
        gOffset = sigmaOffset;
        EmitVertex();
    }
    EndPrimitive();
}
)";

// fragment shader: evaluates the 2D Gaussian falloff per pixel
const char* kGaussianFragmentShaderSrc = R"(
#version 330 core
in vec3 gColor;
in float gAlpha;
in vec2 gOffset;

out vec4 FragColor;

void main() {
    //Squared Mahalanobis distance from the center (gOffset is already in sigma units)
    float d2 = dot(gOffset, gOffset);
    if (d2 > 9.0) discard; // outside 3 sigma, the quad's corners

    // 2D Gaussian: opacity * exp(-1/2 * d^T Sigma'^-1 d)
    float alpha = gAlpha * exp(-0.5 * d2);
    if (alpha < 1.0 / 255.0) discard; // invisible, skip the blend

    FragColor = vec4(gColor, alpha);
}
)";

#ifdef CODEFINE_GLES
// ---------------------------------------------------------------------------
// Gaussian splat vertex shader for WebGL2 / GLES3 (no geometry stage)
//
// Does the work of the vertex + geometry shaders above in one pass: each instance is one
// splat, each of its 4 vertices is one corner of the ellipse quad. The covariance math is
// identical to kGaussianVertexShaderSrc; keep the two in sync. Output feeds the same
// kGaussianFragmentShaderSrc.
// ---------------------------------------------------------------------------
const char* kGaussianGlesVertexShaderSrc = R"(
#version 330 core
layout(location = 0) in vec2 aCorner;     // quad corner, (-1,-1)..(1,1)
layout(location = 1) in uint aSplatIndex; // per instance, already sorted far -> near

uniform sampler2D uSplatData; // 5 RGBA32F texels per SplatVertex, in struct field order
uniform mat4 uView;
uniform mat4 uProj;
uniform vec2 uViewport; // framebuffer size in pixels
uniform mat4 uModelTransforms[32]; //Must match SplatRenderer::kMaxModels
//Live preview of a crop box drag: the selected splats of model uRegionModel are moved
uniform int uRegionModel;    // -1 = off
uniform mat4 uRegionDelta;   // world-space move applied to the splat position
uniform mat4 uRegionLinear;  // rotation * average scale of that move, applied to the splat's shape

out vec3 gColor;
out float gAlpha;
out vec2 gOffset; // position inside the ellipse, in units of sigma

//@VIEW_DEPENDENT_COLOR

mat3 quatToMat3(vec4 q) {
    float w = q.x, x = q.y, y = q.z, z = q.w;
    return mat3(
        1.0 - 2.0*(y*y + z*z), 2.0*(x*y + w*z),       2.0*(x*z - w*y),
        2.0*(x*y - w*z),       1.0 - 2.0*(x*x + z*z), 2.0*(y*z + w*x),
        2.0*(x*z + w*y),       2.0*(y*z - w*x),       1.0 - 2.0*(x*x + y*y));
}

vec4 splatTexel(int texel) {
    int width = textureSize(uSplatData, 0).x;
    int i = int(aSplatIndex) * 5 + texel;
    return texelFetch(uSplatData, ivec2(i % width, i / width), 0);
}

void cull() {
    gl_Position = vec4(0.0, 0.0, 2.0, 1.0); // outside the clip volume, all 4 corners collapse
}

void main() {
    //Unpack SplatVertex: (position, pointSize) (color, alpha) (modelID, scale) (rotation) (shIndex, padding)
    vec4 t0 = splatTexel(0);
    vec4 t1 = splatTexel(1);
    vec4 t2 = splatTexel(2);
    vec4 t3 = splatTexel(3);
    vec4 t4 = splatTexel(4);
    vec3 aPosition = t0.xyz;
    vec3 aScale = t2.yzw;
    vec4 aRotation = t3;

    int modelId = int(floor(t2.x + 0.01));

    //Selected splats carry +0.5 on their model id (see RebuildCombinedBuffer)
    bool selected = fract(t2.x) > 0.25;
    vec3 color = max(t1.rgb + ViewDependentColor(t4.x, modelId, aPosition), 0.0);
    gColor = selected ? mix(color, vec3(0.3, 1.0, 0.4), 0.4) : color;
    gAlpha = t1.a;

    //Quad of +-3 sigma, which contains ~99% of the Gaussian's energy
    vec2 sigmaOffset = aCorner * 3.0;
    gOffset = sigmaOffset;

    mat4 model = uModelTransforms[modelId];
    vec4 worldPos = model * vec4(aPosition, 1.0);
    mat3 regionLinear = mat3(1.0);

    //Crop box drag preview
    if (selected && modelId == uRegionModel) {
        worldPos = uRegionDelta * worldPos;
        regionLinear = mat3(uRegionLinear);
    }
    vec4 t = uView * worldPos;

    //Cull splats behind the camera
    if (t.z > -0.01) { cull(); return; }

    vec4 clip = uProj * t;

    //Skip splats whose center is outside the screen
    if (abs(clip.x) > 1.3 * clip.w || abs(clip.y) > 1.3 * clip.w) { cull(); return; }

    mat3 S = mat3(aScale.x, 0.0, 0.0,
                  0.0, aScale.y, 0.0,
                  0.0, 0.0, aScale.z);
    mat3 A = mat3(uView) * regionLinear * mat3(model) * quatToMat3(normalize(aRotation)) * S;

    float fx = uProj[0][0] * uViewport.x * 0.5;
    float fy = uProj[1][1] * uViewport.y * 0.5;

    float limX = 1.3 / uProj[0][0];
    float limY = 1.3 / uProj[1][1];
    float tx = clamp(t.x / t.z, -limX, limX) * t.z;
    float ty = clamp(t.y / t.z, -limY, limY) * t.z;

    vec3 j0 = vec3(-fx / t.z, 0.0, fx * tx / (t.z * t.z));
    vec3 j1 = vec3(0.0, -fy / t.z, fy * ty / (t.z * t.z));

    vec3 b0 = j0 * A;
    vec3 b1 = j1 * A;
    float covA = dot(b0, b0) + 0.3;
    float covB = dot(b0, b1);
    float covC = dot(b1, b1) + 0.3;

    float mid = 0.5 * (covA + covC);
    float det = covA * covC - covB * covB;
    float disc = sqrt(max(0.1, mid * mid - det));
    float lambda1 = mid + disc;
    float lambda2 = max(mid - disc, 0.01);

    vec2 v1 = (abs(covB) < 1e-6) ? vec2(1.0, 0.0) : normalize(vec2(covB, lambda1 - covA));
    vec2 v2 = vec2(-v1.y, v1.x);

    vec2 pixelToNdc = 2.0 / uViewport;
    vec2 axis1 = sqrt(lambda1) * v1 * pixelToNdc;
    vec2 axis2 = sqrt(lambda2) * v2 * pixelToNdc;

    //Same corner placement as the desktop geometry shader (scaled by w for clip space)
    vec2 ndcOffset = sigmaOffset.x * axis1 + sigmaOffset.y * axis2;
    gl_Position = vec4(clip.xy + ndcOffset * clip.w, clip.z, clip.w);
}
)";

//The splat texture is read as raw SplatVertex structs, 5 texels (20 floats) each
constexpr int kTexelsPerSplat = 5;
static_assert(sizeof(SplatVertex) == kTexelsPerSplat * 4 * sizeof(float), "SplatVertex must stay 5 RGBA32F texels");
static_assert(offsetof(SplatVertex, color) == 4 * sizeof(float), "texel 1 = color, alpha");
static_assert(offsetof(SplatVertex, modelID) == 8 * sizeof(float), "texel 2 = modelID, scale");
static_assert(offsetof(SplatVertex, rotation) == 12 * sizeof(float), "texel 3 = rotation");
static_assert(offsetof(SplatVertex, shIndex) == 16 * sizeof(float), "texel 4 = shIndex, padding");

constexpr int kSplatTextureWidth = 4095; //Texels per row, a multiple of 5 so a splat never wraps
#endif

} // namespace

SplatRenderer::SplatRenderer() {
    m_shader = std::make_shared<Shader>(kVertexShaderSrc, kFragmentShaderSrc);
#ifdef CODEFINE_GLES
    const std::string gaussianVertex = WithViewDependentColor(kGaussianGlesVertexShaderSrc);
    m_gaussianShader = std::make_shared<Shader>(gaussianVertex.c_str(), kGaussianFragmentShaderSrc);
#else
    const std::string gaussianVertex = WithViewDependentColor(kGaussianVertexShaderSrc);
    m_gaussianShader = std::make_shared<Shader>(gaussianVertex.c_str(), kGaussianGeometryShaderSrc, kGaussianFragmentShaderSrc);
#endif

    //View-dependent colour texture, a 1x1 placeholder until a model with SH is added.
    //Half floats are not filterable everywhere; texelFetch ignores filtering, but NEAREST keeps it "complete".
    glGenTextures(1, &m_shTexture);
    glBindTexture(GL_TEXTURE_2D, m_shTexture);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    const uint16_t zero[4] = { 0, 0, 0, 0 };
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA16F, 1, 1, 0, GL_RGBA, GL_HALF_FLOAT, zero);
    glBindTexture(GL_TEXTURE_2D, 0);

    //Alloclate the vao/vbo buffers
    glGenVertexArrays(1, &m_vao);
    glGenBuffers(1, &m_vbo);
    glGenBuffers(1, &m_ebo);

    //Set these as the active buffers, further functions calling the buffers will ref these
    glBindVertexArray(m_vao);
    glBindBuffer(GL_ARRAY_BUFFER, m_vbo);

    //Enables array from buffer, else it will read all as default values
    glEnableVertexAttribArray(0);
    //Set how to read the btyes, casted as SplatVertex, same for the rest
    glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, sizeof(SplatVertex),
        reinterpret_cast<void*>(offsetof(SplatVertex, position)));

    glEnableVertexAttribArray(1);
    glVertexAttribPointer(1, 1, GL_FLOAT, GL_FALSE, sizeof(SplatVertex),
        reinterpret_cast<void*>(offsetof(SplatVertex, pointSize)));

    glEnableVertexAttribArray(2);
    glVertexAttribPointer(2, 3, GL_FLOAT, GL_FALSE, sizeof(SplatVertex),
        reinterpret_cast<void*>(offsetof(SplatVertex, color)));

    glEnableVertexAttribArray(3);
    glVertexAttribPointer(3, 1, GL_FLOAT, GL_FALSE, sizeof(SplatVertex),
        reinterpret_cast<void*>(offsetof(SplatVertex, alpha)));

    glEnableVertexAttribArray(4);
    glVertexAttribPointer(4, 1, GL_FLOAT, GL_FALSE, sizeof(SplatVertex),
        reinterpret_cast<void*>(offsetof(SplatVertex, modelID)));

    //Only read by the Gaussian shader (point cloud shader ignores them)
    glEnableVertexAttribArray(5);
    glVertexAttribPointer(5, 3, GL_FLOAT, GL_FALSE, sizeof(SplatVertex),
        reinterpret_cast<void*>(offsetof(SplatVertex, scale)));

    glEnableVertexAttribArray(6);
    glVertexAttribPointer(6, 4, GL_FLOAT, GL_FALSE, sizeof(SplatVertex),
        reinterpret_cast<void*>(offsetof(SplatVertex, rotation)));

    glEnableVertexAttribArray(7);
    glVertexAttribPointer(7, 1, GL_FLOAT, GL_FALSE, sizeof(SplatVertex),
        reinterpret_cast<void*>(offsetof(SplatVertex, shIndex)));

    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, m_ebo);

    ///Unbinds the vao but setting it to 0
    glBindVertexArray(0);

#ifdef CODEFINE_GLES
    const float corners[8] = { -1.0f, -1.0f, 1.0f, -1.0f, -1.0f, 1.0f, 1.0f, 1.0f }; //Triangle strip order
    glGenVertexArrays(1, &m_quadVao);
    glGenBuffers(1, &m_quadVbo);
    glGenBuffers(1, &m_orderVbo);
    glGenTextures(1, &m_splatTexture);

    glBindVertexArray(m_quadVao);
    glBindBuffer(GL_ARRAY_BUFFER, m_quadVbo);
    glBufferData(GL_ARRAY_BUFFER, sizeof(corners), corners, GL_STATIC_DRAW);
    glEnableVertexAttribArray(0);
    glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 2 * sizeof(float), nullptr);

    glBindBuffer(GL_ARRAY_BUFFER, m_orderVbo);
    glEnableVertexAttribArray(1);
    glVertexAttribIPointer(1, 1, GL_UNSIGNED_INT, sizeof(unsigned int), nullptr);
    glVertexAttribDivisor(1, 1); //One splat index per quad
    glBindVertexArray(0);

    //Float textures are not filterable in WebGL2; texelFetch ignores filtering but the
    //texture must still be "complete", so no mipmaps
    glBindTexture(GL_TEXTURE_2D, m_splatTexture);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glBindTexture(GL_TEXTURE_2D, 0);
#endif

    m_totalSplatCount = 0;
}

//wait() only throws future_error when the future has no state, which valid() rules out
// NOLINTNEXTLINE(bugprone-exception-escape)
SplatRenderer::~SplatRenderer() {
#ifndef CODEFINE_GLES
    //The worker thread reads our members, wait for it before anything is torn down.
    //wait() rather than get(): get() rethrows a sort that threw, and a destructor must not throw
    if (m_sortFuture.valid()) m_sortFuture.wait();
#endif
    m_models.clear(); //Removed unique ptrs
#ifdef CODEFINE_GLES
    //The web build can tear a viewer down and create another in the same context
    glDeleteTextures(1, &m_splatTexture);
    glDeleteTextures(1, &m_shTexture);
    glDeleteBuffers(1, &m_orderVbo);
    glDeleteBuffers(1, &m_quadVbo);
    glDeleteVertexArrays(1, &m_quadVao);
    glDeleteBuffers(1, &m_ebo);
    glDeleteBuffers(1, &m_vbo);
    glDeleteVertexArrays(1, &m_vao);
#endif
}

void SplatRenderer::SetSplats(const std::vector<SplatVertex>& splats, std::string splatName,
                              std::shared_ptr<const SplatShTable> sh) {
    std::unique_ptr< SplatModel>model = std::make_unique<SplatModel>();
    model.get()->SetSplat(splats);
    model.get()->SetSh(std::move(sh));
    model.get()->SetName(splatName);
    m_models.push_back(std::move(model));
    model = nullptr;
    m_totalCreatedCount++;
    m_modified = true;
}

void SplatRenderer::RemoveModel(int index) {
    if (index < 0 || index >= static_cast<int>(m_models.size()))
        return;

    m_models.erase(m_models.begin() + index);

    //Keep the selection pointing at the same model, or clear it if that model was removed
    if (m_selectedModelIndex == index)
        m_selectedModelIndex = -1;
    else if (m_selectedModelIndex > index)
        --m_selectedModelIndex;

    m_modified = true; //Model IDs in the combined buffer are now stale
}

SplatModel* SplatRenderer::GetModel(int index) {
    if (index < 0 || index >= static_cast<int>(m_models.size()))
        return nullptr;
    return m_models[index].get();
}


void SplatRenderer::UpdateModel(SplatModel* model, const std::vector<SplatVertex>& splats) {
    model->SetSplat(splats);
    m_modified = true;
}

void SplatRenderer::SetModelHidden(int index, bool hidden) {
    SplatModel* model = GetModel(index);
    if (!model || model->GetIsHidden() == hidden)
        return;
    model->SetHidden(hidden);
    m_modified = true; //Hidden models are left out of the combined buffer
}

void SplatRenderer::TranslateModel(SplatModel* model, const glm::vec3& delta) {
    model->Translate(delta); // no buffer rebuild needed -- transform is GPU-side
}

void SplatRenderer::SetSelection(int modelIndex, std::vector<uint32_t> indices) {
    if (!GetModel(modelIndex) || indices.empty()) {
        ClearSelection();
        return;
    }
    m_selectionModel = modelIndex;
    m_selection = std::move(indices);
    m_modified = true; //The selection is marked in the combined buffer
}

void SplatRenderer::ClearSelection() {
    if (m_selectionModel < 0) return;
    m_selectionModel = -1;
    m_selection.clear();
    m_regionModel = -1;
    m_modified = true;
}

void SplatRenderer::SetRegionPreview(const glm::mat4& deltaWorld) {
    if (m_selectionModel < 0) {
        m_regionModel = -1;
        return;
    }
    glm::mat3 rotation;
    float factor;
    DecomposeRegionDelta(deltaWorld, rotation, factor);

    m_regionModel = m_selectionModel;
    m_regionDelta = deltaWorld;
    m_regionLinear = glm::mat4(rotation * factor);
}

void SplatRenderer::SetRegionUniforms(const Shader& shader) const {
    shader.setInt("uRegionModel", m_regionModel);
    shader.setMat4("uRegionDelta", m_regionDelta);
    shader.setMat4("uRegionLinear", m_regionLinear);
}

void SplatRenderer::ScaleModel(SplatModel* model, const glm::vec3& delta)
{
    model->Scale(delta);
}

void SplatRenderer::RotateModel(SplatModel* model, const float deltaAngle, const glm::vec3& deltaAxis)
{
    model->Rotate(deltaAngle, deltaAxis);
}

void SplatRenderer::Draw(const glm::mat4& view, const glm::mat4& proj, float viewportWidthPixels,
                         float viewportHeightPixels, const glm::vec3& camPos) {

    if (m_modified) RebuildCombinedBuffer();
    if (m_models.size() == 0) return;

    //Both modes draw translucent splats, so neither tests or writes depth
    glDisable(GL_DEPTH_TEST);

    switch (m_renderMode) {
    case RenderMode::GaussianSplat:
        DrawGaussian(view, proj, viewportWidthPixels, viewportHeightPixels);
        break;
    case RenderMode::PointCloud:
    default:
        DrawPointCloud(proj * view, viewportHeightPixels, camPos);
        break;
    }

    glEnable(GL_DEPTH_TEST);
}

void SplatRenderer::DrawGaussian(const glm::mat4& view, const glm::mat4& proj,
                                 float viewportWidthPixels, float viewportHeightPixels) {
    //Spalts are drawn back to front.
    glEnable(GL_BLEND);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);

    m_gaussianShader->use();
    m_gaussianShader->setMat4("uView", view);
    m_gaussianShader->setMat4("uProj", proj);
    m_gaussianShader->setVec2("uViewport", glm::vec2(viewportWidthPixels, viewportHeightPixels));
    SetRegionUniforms(*m_gaussianShader);

    std::vector<glm::mat4> transforms;
    transforms.reserve(m_models.size());
    for (const auto& model : m_models) transforms.push_back(model->GetTransform());
    m_gaussianShader->setMat4Array("uModelTransforms", transforms);

    //View-dependent colour: the camera in each model's own space (so moving or rotating a model keeps
    //its shine right) and the SH degree to draw it with
    const glm::vec3 camWorld = glm::vec3(glm::inverse(view)[3]);
    std::vector<glm::vec4> modelCams;
    modelCams.reserve(m_models.size());
    for (size_t i = 0; i < m_models.size(); ++i) {
        const glm::mat4& transform = transforms[i];
        int degree = i < m_shDegree.size() ? m_shDegree[i] : 0;
        glm::vec3 camLocal(0.0f);
        //A model scaled to nothing has no inverse: draw it with its base colour
        if (degree > 0 && std::abs(glm::determinant(glm::mat3(transform))) > 1e-12f) {
            camLocal = glm::vec3(glm::inverse(transform) * glm::vec4(camWorld, 1.0f));
        } else {
            degree = 0;
        }
        modelCams.emplace_back(camLocal, static_cast<float>(degree));
    }
    m_gaussianShader->setVec4Array("uModelCam", modelCams);
    glActiveTexture(GL_TEXTURE1);
    glBindTexture(GL_TEXTURE_2D, m_shTexture);
    m_gaussianShader->setInt("uShData", 1);
    glActiveTexture(GL_TEXTURE0);

#ifdef CODEFINE_GLES
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, m_splatTexture);
    m_gaussianShader->setInt("uSplatData", 0);

    //Blending is order dependent, so the order is far -> near
    SortSplatsBackToFront(view);

    //One instanced ellipse quad per splat, in sorted order
    glBindVertexArray(m_quadVao);
    glDrawArraysInstanced(GL_TRIANGLE_STRIP, 0, 4, static_cast<GLsizei>(m_totalSplatCount));
#else
    glBindVertexArray(m_vao);

    //Blending is order dependent, so the order is far -> near
    SortSplatsBackToFront(view);

    //Each point becomes one ellipse quad in the shader
    glDrawElements(GL_POINTS, static_cast<GLsizei>(m_totalSplatCount), GL_UNSIGNED_INT, 0);
#endif

    glBindVertexArray(0);
}

void SplatRenderer::SortSplatsBackToFront(const glm::mat4& view) {
#ifndef CODEFINE_GLES
    //Pick up a finished background sort. While one is still running keep drawing the old order.
    if (m_sortFuture.valid()) {
        if (m_sortFuture.wait_for(std::chrono::seconds(0)) != std::future_status::ready) return;
        m_sortFuture.get();
        ApplyPendingSort();
    }
#endif

    std::vector<glm::mat4> transforms;
    transforms.reserve(m_models.size());
    for (const auto& model : m_models) transforms.push_back(model->GetTransform());

    //The order only depends on the camera, the model transforms and the splat set
    //Small camera changes barely alter order, so only re-sort past a certain threshold
    const glm::mat4 invView = glm::inverse(view);
    const glm::vec3 camPos = glm::vec3(invView[3]);
    const glm::vec3 camForward = -glm::vec3(invView[2]);
    if (!m_sortDirty && transforms == m_lastSortTransforms) {
        const bool rotated = glm::dot(camForward, m_lastSortForward) < kSortRotationCos;
        const bool moved = glm::length(camPos - m_lastSortPos) > kSortMoveFraction * m_lastSortRange;
        if (!rotated && !moved) return;
    }

    //Snapshot the inputs so the sort never reads state the main thread is changing
    m_pendingView = view;
    m_pendingTransforms = std::move(transforms);
    m_pendingPos = camPos;
    m_pendingForward = camForward;

#ifndef CODEFINE_GLES
    //Normally sort on a worker thread. The first sort after the splat set changed runs
    //right now, otherwise the draw would use an index buffer for the old splat set.
    if (!m_sortDirty) {
        m_sortFuture = std::async(std::launch::async, [this] { BuildSortOrder(); });
        return;
    }
#endif
    BuildSortOrder();
    ApplyPendingSort();
}

//CPU only (no GL calls), safe to run on a worker thread.
//Reads m_combined and the m_pending* snapshot, writes m_pendingOrder and m_pendingRange.
void SplatRenderer::BuildSortOrder() {
    //View-space z of a splat = row 2 of (view * model) dot (position, 1).
    //Computed once per model, then it is a single dot product per splat.
    std::vector<glm::vec4> depthRows;
    depthRows.reserve(m_pendingTransforms.size());
    for (const glm::mat4& m : m_pendingTransforms) {
        glm::mat4 mv = m_pendingView * m;
        depthRows.emplace_back(mv[0][2], mv[1][2], mv[2][2], mv[3][2]);
    }

    m_sortKeys.resize(m_totalSplatCount);
    for (size_t i = 0; i < m_totalSplatCount; ++i) {
        const SplatVertex& s = m_combined[i];
        m_sortKeys[i] = glm::dot(depthRows[static_cast<size_t>(s.modelID)], glm::vec4(s.position, 1.0f));
    }

    //Camera looks down -z, so farther = more negative z = comes first
    m_pendingOrder.resize(m_totalSplatCount);

    //Comparison sort too slow for this many splats
    //Instead it has 3 passes O(n + 65536 + n) = O (n) instead of std::sort O(n logn)
    //1st Pass (Count): Modulo each depth by 65536 (16 bits), place it into a bucket based onthe result
    //2nd Pass (Prefix): Alloclate space for each bucket slot in array, e.g.
    // Bucket 0 has 2 items, it gets slots 0 - 1
    // Bucket 1 has 5 items, it gets slots 2 - 6
    // etc.
    //3rd Pass (Scatter): Iterate through the splat list and place each splat into an empty space alloclated to the bucket, e.g.
    //  Splat 5 & 77 belongs to bucket 0, Splat 6, 11 & 33 belong to bucket 1
    // m_sortOrder = [5, 77, 6, 11, 33, ...]

    m_pendingRange = 1.0f;

    //Skip if no splats somehow
    if (m_totalSplatCount > 0) {
        //Min and max of the finite keys only: a NaN or infinite key (bad data, or a
        //transform scaled out of range) would make the range NaN / inf and put every splat in one bucket
        float minKey = std::numeric_limits<float>::max();
        float maxKey = std::numeric_limits<float>::lowest();
        for (float key : m_sortKeys) {
            if (!std::isfinite(key)) continue;
            minKey = std::min(minKey, key);
            maxKey = std::max(maxKey, key);
        }
        if (minKey > maxKey) minKey = maxKey = 0.0f; //No finite key at all
        //Range of min to max value
        float range = maxKey - minKey;
        if (!std::isfinite(range)) range = std::numeric_limits<float>::max(); //Overflowed: keys far apart
        m_pendingRange = range;
        //Number of buckets (1u bitshifted 16 = 16bits = 65536)
        constexpr unsigned int kBuckets = 1u << 16;
        //Scale factor, convert depth into nunmber, if range is 0, move to bucket 1 (do not divide by 0)
        const float toBucket = range > 0.0f ? (kBuckets - 1) / range : 0.0f;
        //Bucket of a key, always in [0, kBuckets - 1]: a non-finite key goes to the nearest end
        //(NaN to the far end). Converting NaN or an out-of-range float to unsigned is undefined.
        const auto bucketOf = [minKey, toBucket](float key) -> unsigned int {
            const float t = (key - minKey) * toBucket;
            if (!(t > 0.0f)) return 0u; //Also NaN
            if (t >= static_cast<float>(kBuckets - 1)) return kBuckets - 1;
            return static_cast<unsigned int>(t);
        };

        //Pass 1: Count
        m_sortBucketCounts.assign(kBuckets + 1, 0u);
        //Interation 1, compute bucket sizes
        for (float key : m_sortKeys)
            ++m_sortBucketCounts[bucketOf(key) + 1];

        //Pass 2: Prefix
        //Shift by +1, each slot is the sum of the slost behind and itself
        //(Alloclating space for each bucket slot)
        for (unsigned int bSlot = 1; bSlot <= kBuckets; ++bSlot)
            m_sortBucketCounts[bSlot] += m_sortBucketCounts[bSlot - 1]; //counts[bSlot] = first slot of bucket bSlot

        //Pass 3: Scatter
        //Put each splat into their next open bucket slot sequentalldept
        for (size_t i = 0; i < m_totalSplatCount; ++i) {
            unsigned int bucket = bucketOf(m_sortKeys[i]); //Calculate bucket
            m_pendingOrder[m_sortBucketCounts[bucket]++] = static_cast<unsigned int>(i); //Add into bucket slot
        }
    }
}

//Main thread only (makes GL calls). Publishes the finished sort and records what it was for.
void SplatRenderer::ApplyPendingSort() {
    m_sortOrder.swap(m_pendingOrder);

#ifdef CODEFINE_GLES
    //Per-instance splat index buffer read by the quad VAO
    glBindBuffer(GL_ARRAY_BUFFER, m_orderVbo);
    glBufferSubData(GL_ARRAY_BUFFER, 0,
        static_cast<GLsizeiptr>(m_sortOrder.size() * sizeof(unsigned int)), m_sortOrder.data());
#else
    //The VAO is bound by caller, this updates its element buffer
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, m_ebo);
    glBufferSubData(GL_ELEMENT_ARRAY_BUFFER, 0,
        static_cast<GLsizeiptr>(m_sortOrder.size() * sizeof(unsigned int)), m_sortOrder.data());
#endif

    //Set sorted values
    m_lastSortPos = m_pendingPos;
    m_lastSortForward = m_pendingForward;
    m_lastSortRange = m_pendingRange;
    m_lastSortTransforms = m_pendingTransforms;
    m_sortDirty = false;
}

void SplatRenderer::DrawPointCloud(const glm::mat4& viewProj, float viewportHeightPixels, const glm::vec3& camPos) {

    m_shader->use();
    m_shader->setMat4("uViewProj", viewProj);
    m_shader->setFloat("uPixelsPerUnit", viewportHeightPixels * 0.5f);
    SetRegionUniforms(*m_shader);

    std::vector<glm::mat4> transforms;
    transforms.reserve(m_models.size());
    for (const auto& model : m_models) transforms.push_back(model->GetTransform());
    m_shader->setMat4Array("uModelTransforms", transforms);

    glBindVertexArray(m_vao);

    //Sorting is disabled for now (false)
    if (m_sortEnabled && false) {
        auto t0 = std::chrono::high_resolution_clock::now();

        auto worldPos = [&](unsigned int idx) {
            int mid = static_cast<int>(m_combined[idx].modelID);
            return glm::vec3(m_models[mid]->GetTransform() * glm::vec4(m_combined[idx].position, 1.0f));
            };

        std::vector<unsigned int> order(m_totalSplatCount);
        std::iota(order.begin(), order.end(), 0u);
        std::sort(order.begin(), order.end(), [&](unsigned int a, unsigned int b) {
            glm::vec3 wa = worldPos(a), wb = worldPos(b);
            float distA = glm::dot(wa - camPos, wa - camPos);
            float distB = glm::dot(wb - camPos, wb - camPos);
            return distA > distB;
            });

        glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, m_ebo);
        glBufferSubData(GL_ELEMENT_ARRAY_BUFFER, 0,
            static_cast<GLsizeiptr>(order.size() * sizeof(unsigned int)), order.data());

        auto t1 = std::chrono::high_resolution_clock::now();
        float ms = std::chrono::duration<float, std::milli>(t1 - t0).count();

        if (ms > kSortBudgetMs) {
            m_framesOverBudget++;
            m_framesUnderBudget = 0;
            if (m_framesOverBudget >= kDisableAfterFrames) {
                m_sortEnabled = false;
                m_framesOverBudget = 0;
            }
        }
        else {
            m_framesOverBudget = 0;
        }

        glDrawElements(GL_POINTS, static_cast<GLsizei>(m_totalSplatCount), GL_UNSIGNED_INT, 0);
    }
    else {
        glDrawArrays(GL_POINTS, 0, static_cast<GLsizei>(m_totalSplatCount)); // failsafe fallback

        m_framesUnderBudget++;
        if (m_framesUnderBudget >= kReEnableAfterFrames) {
            m_sortEnabled = true;
            m_framesUnderBudget = 0;
        }
    }

    glBindVertexArray(0);
}

std::string SplatRenderer::GetModelName(size_t indexNum)
{

    if (indexNum >= m_models.size())
        return std::string();

    return m_models[indexNum].get()->GetName();
}

size_t SplatRenderer::TotalSplatCount() const
{
    size_t count = 0;

    for (const std::unique_ptr<SplatModel>& model : m_models)
        count += model.get()->GetCount();

    return count;
}

size_t SplatRenderer::GetSplatCount(int modelIndex) const
{
    if (modelIndex < 0 || modelIndex >= static_cast<int>(m_models.size()))
        return 0;
    return m_models[modelIndex].get()->GetCount();
}

int SplatRenderer::GetSelectedModel()
{
    return m_selectedModelIndex;
}

void SplatRenderer::SelectModel(int index)
{
    if (index < 0 || index >= static_cast<int>(m_models.size()))
        m_selectedModelIndex = -1;
    else
        m_selectedModelIndex = index;
}

void SplatRenderer::NudgeSelectedModel(const glm::vec3& direction)
{
    if (SplatModel* model = GetModel(m_selectedModelIndex)) {
        model->Translate(direction * kNudgeStep);
    }
}


void SplatRenderer::RebuildCombinedBuffer()
{
#ifndef CODEFINE_GLES
    //A background sort reads m_combined, let it finish and drop its result (the splat set is changing)
    if (m_sortFuture.valid()) m_sortFuture.get();
#endif
    m_combined.clear();
    UpdateShTexture();

    for (size_t modelIdx = 0; modelIdx < m_models.size(); ++modelIdx) {
        //Skipped, but modelIdx stays the model's slot in the transform array
        if (m_models[modelIdx]->GetIsHidden()) continue;
        const auto& splats = m_models[modelIdx]->splats();
        //Copy, about to mutate modelId
        const bool hasSelection = static_cast<int>(modelIdx) == m_selectionModel;
        size_t nextSelected = 0; //Next entry of m_selection still to mark
        size_t splatIdx = 0;
        const int shBase = m_shDegree[modelIdx] > 0 ? m_shBase[modelIdx] : -1;
        for (SplatVertex v : splats) {
            v.modelID = static_cast<float>(modelIdx);
            //Row in m_shTexture: the model's first row + the splat's row in its own table
            if (shBase >= 0 && v.shIndex >= 0.0f) {
                const size_t row = static_cast<size_t>(shBase) + static_cast<size_t>(v.shIndex);
                v.shIndex = row < kMaxShRows ? static_cast<float>(row) : -1.0f;
            } else {
                v.shIndex = -1.0f;
            }
            //Selected splats are marked with +0.5, every reader truncates the id to get the model back
            if (hasSelection && nextSelected < m_selection.size() && m_selection[nextSelected] == splatIdx) {
                v.modelID += 0.5f;
                ++nextSelected;
            }
            ++splatIdx;
            m_combined.push_back(v);
        }
    }

    m_totalSplatCount = m_combined.size();

    glBindBuffer(GL_ARRAY_BUFFER, m_vbo);
    glBufferData(GL_ARRAY_BUFFER, static_cast<GLsizeiptr>(m_combined.size() * sizeof(SplatVertex)),
        m_combined.data(), GL_STATIC_DRAW);

    glBindVertexArray(m_vao);
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, m_ebo);
    glBufferData(GL_ELEMENT_ARRAY_BUFFER, static_cast<GLsizeiptr>(m_combined.size() * sizeof(unsigned int)),
        nullptr, GL_DYNAMIC_DRAW); // reserve space; sort fills it in every frame
    glBindVertexArray(0);

#ifdef CODEFINE_GLES
    glBindBuffer(GL_ARRAY_BUFFER, m_orderVbo);
    glBufferData(GL_ARRAY_BUFFER, static_cast<GLsizeiptr>(m_combined.size() * sizeof(unsigned int)),
        nullptr, GL_DYNAMIC_DRAW); // reserve space; sort fills it in
    UploadSplatTexture();
#endif

    m_modified = false;
    m_sortDirty = true; //Splat set changed, the cached Gaussian order is stale
}

void SplatRenderer::UpdateShTexture()
{
    const size_t modelCount = m_models.size();
    //Every model's table, hidden ones included, so hiding a model doesn't re-upload the texture
    std::vector<std::shared_ptr<const SplatShTable>> tables(modelCount);
    for (size_t i = 0; i < modelCount; ++i) {
        const std::shared_ptr<const SplatShTable>& sh = m_models[i]->GetSh();
        if (sh && sh->degree > 0 && sh->Rows() > 0) tables[i] = sh;
    }
    if (tables == m_shUploaded && m_shBase.size() == modelCount) return; //Same tables in the same slots

    m_shUploaded = std::move(tables);
    m_shBase.assign(modelCount, -1);
    m_shDegree.assign(modelCount, 0);

    //Rows are packed one model after another
    size_t rows = 0;
    for (size_t i = 0; i < modelCount; ++i) {
        const SplatShTable* sh = m_shUploaded[i].get();
        if (!sh || rows + sh->Rows() > kMaxShRows) continue;
        m_shBase[i] = static_cast<int>(rows);
        rows += sh->Rows();
    }

    const size_t texels = rows * SplatShTable::kTexelsPerRow;
    const size_t texRows = std::max<size_t>(1, (texels + kShTextureWidth - 1) / kShTextureWidth);
    GLint maxSize = 0;
    glGetIntegerv(GL_MAX_TEXTURE_SIZE, &maxSize);

    const auto drawWithoutSh = [this] {
        m_shBase.assign(m_shBase.size(), -1);
        const uint16_t zero[4] = { 0, 0, 0, 0 };
        glBindTexture(GL_TEXTURE_2D, m_shTexture);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA16F, 1, 1, 0, GL_RGBA, GL_HALF_FLOAT, zero);
        glBindTexture(GL_TEXTURE_2D, 0);
    };
    if (rows == 0) {
        drawWithoutSh();
        return;
    }
    if (texRows > static_cast<size_t>(maxSize) || kShTextureWidth > static_cast<size_t>(maxSize)) {
        if (!m_shLoggedTooBig) {
            std::cerr << "[SplatRenderer] the scene's view-dependent colour is larger than the GPU's texture "
                      << "size limit; drawing base colours only." << std::endl;
            m_shLoggedTooBig = true;
        }
        drawWithoutSh();
        return;
    }

    try {
        std::vector<uint16_t> data(kShTextureWidth * texRows * 4, 0);
        for (size_t i = 0; i < modelCount; ++i) {
            if (m_shBase[i] < 0) continue;
            const std::vector<uint16_t>& halfs = m_shUploaded[i]->halfs;
            std::copy(halfs.begin(), halfs.end(),
                      data.begin() + static_cast<std::ptrdiff_t>(static_cast<size_t>(m_shBase[i]) * SplatShTable::kHalfsPerRow));
            m_shDegree[i] = m_shUploaded[i]->degree;
        }
        glBindTexture(GL_TEXTURE_2D, m_shTexture);
        glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA16F, static_cast<GLsizei>(kShTextureWidth),
                     static_cast<GLsizei>(texRows), 0, GL_RGBA, GL_HALF_FLOAT, data.data());
        glBindTexture(GL_TEXTURE_2D, 0);
    } catch (const std::bad_alloc&) {
        std::cerr << "[SplatRenderer] not enough memory for the view-dependent colour; drawing base colours only."
                  << std::endl;
        m_shDegree.assign(modelCount, 0);
        drawWithoutSh();
    }
}

#ifdef CODEFINE_GLES
void SplatRenderer::UploadSplatTexture()
{
    constexpr size_t kSplatsPerRow = kSplatTextureWidth / kTexelsPerSplat;
    const size_t count = m_combined.size();
    const size_t rows = std::max<size_t>(1, (count + kSplatsPerRow - 1) / kSplatsPerRow);

    GLint maxSize = 0;
    glGetIntegerv(GL_MAX_TEXTURE_SIZE, &maxSize);
    if (rows > static_cast<size_t>(maxSize))
        std::cerr << "[SplatRenderer] " << count << " splats exceed the GPU's texture size limit; "
                  << "only the first " << static_cast<size_t>(maxSize) * kSplatsPerRow << " will draw." << std::endl;
    const GLsizei texRows = static_cast<GLsizei>(std::min(rows, static_cast<size_t>(maxSize)));
    const size_t uploadCount = std::min(count, static_cast<size_t>(texRows) * kSplatsPerRow);

    glBindTexture(GL_TEXTURE_2D, m_splatTexture);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA32F, kSplatTextureWidth, texRows, 0, GL_RGBA, GL_FLOAT, nullptr);

    //Full rows in one go, then whatever is left over in a partial last row
    const size_t fullRows = uploadCount / kSplatsPerRow;
    const size_t remainder = uploadCount % kSplatsPerRow;
    if (fullRows > 0)
        glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, kSplatTextureWidth, static_cast<GLsizei>(fullRows),
            GL_RGBA, GL_FLOAT, m_combined.data());
    if (remainder > 0)
        glTexSubImage2D(GL_TEXTURE_2D, 0, 0, static_cast<GLint>(fullRows), static_cast<GLsizei>(remainder * kTexelsPerSplat), 1,
            GL_RGBA, GL_FLOAT, m_combined.data() + fullRows * kSplatsPerRow);
    glBindTexture(GL_TEXTURE_2D, 0);
}
#endif
