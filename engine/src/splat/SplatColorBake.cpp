/******************************************************************************
 * File:        SplatColorBake.cpp
 * Project:     Genesis
 * Author(s):	Ethan Ng Yong Le   (Primary, 100%)
 *
 * Description:
 * This file contains the definition of BakeSplatColors: a small CPU Gaussian splat
 * rasteriser (EWA projection, front-to-back alpha blending, colour and depth), the
 * ring of bake cameras around the model, and the per-target colour gathering. Views
 * are split across threads, each with its own image buffers and colour sums.
 *
 * Copyright 2026 DigiPen Institute of Technology Singapore.
 * All rights reserved.
 ******************************************************************************/
#include "SplatColorBake.h"

#include <glm/gtc/quaternion.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <system_error>
#include <thread>

namespace {

constexpr int kViewSize = 640;                            //Pixels per side of each bake view
constexpr int kAzimuths = 16;                             //Views per ring
constexpr std::array<float, 3> kElevations = { -20.0f, 10.0f, 40.0f }; //Degrees, one ring each
constexpr float kHalfFov = 0.4363323f;                    //25 degrees
constexpr float kDistance = 2.6f;                         //Camera distance, in model radii
constexpr int kMaxFootprint = 48;                         //Splats wider than this (in pixels) are haze; skipped
constexpr float kMinAlpha = 1.0f / 255.0f;
constexpr float kOpaque = 1e-3f;                          //Transmittance below which a pixel is finished
constexpr float kPi = 3.14159265f;

struct View {
    glm::mat3 rotation; //World to camera: x right, y down, z forward
    glm::vec3 translation;
    glm::vec3 forward;  //World-space viewing direction
    float focal = 0.0f;
};

//One rendered view: colour and depth weighted by coverage, and the coverage itself.
struct Image {
    std::vector<glm::vec3> rgb;
    std::vector<float> depth;
    std::vector<float> coverage;
    std::vector<float> transmittance;
};

//A splat projected into one view.
struct Projected {
    float u, v;       //Centre in pixels
    float a, b, c;    //Inverse 2D covariance (xx, xy, yy)
    float depth;
    int radius;       //Footprint half-size in pixels
    uint32_t index;
};

glm::quat ToQuat(const glm::vec4& wxyz) { return glm::quat(wxyz.x, wxyz.y, wxyz.z, wxyz.w); }

//Per-axis median of the opaque splats' positions (the model's middle, ignoring haze), and
//the 98th percentile of their distance from it.
void ModelBounds(const std::vector<SplatVertex>& scene, glm::vec3& centre, float& radius) {
    std::vector<glm::vec3> points;
    for (const SplatVertex& s : scene) {
        if (s.alpha > 0.5f) points.push_back(s.position);
    }
    if (points.size() < 16) {
        points.clear();
        for (const SplatVertex& s : scene) points.push_back(s.position);
    }
    for (int axis = 0; axis < 3; ++axis) {
        std::vector<float> values(points.size());
        std::transform(points.begin(), points.end(), values.begin(), [axis](const glm::vec3& p) { return p[axis]; });
        std::nth_element(values.begin(), values.begin() + static_cast<std::ptrdiff_t>(values.size() / 2), values.end());
        centre[axis] = values[values.size() / 2];
    }
    std::vector<float> distances(points.size());
    std::transform(points.begin(), points.end(), distances.begin(),
                   [&centre](const glm::vec3& p) { return glm::length(p - centre); });
    const size_t at = std::min(distances.size() - 1, static_cast<size_t>(static_cast<double>(distances.size()) * 0.98));
    std::nth_element(distances.begin(), distances.begin() + static_cast<std::ptrdiff_t>(at), distances.end());
    radius = std::max(distances[at], 1e-4f);
}

std::vector<View> BakeViews(const glm::vec3& centre, float radius) {
    std::vector<View> views;
    const glm::vec3 up(0.0f, 1.0f, 0.0f); //Engine space is y up
    for (float elevation : kElevations) {
        const float el = elevation * kPi / 180.0f;
        for (int k = 0; k < kAzimuths; ++k) {
            const float az = 2.0f * kPi * static_cast<float>(k) / kAzimuths;
            const glm::vec3 direction(std::cos(el) * std::cos(az), std::sin(el), std::cos(el) * std::sin(az));
            const glm::vec3 eye = centre + direction * (radius * kDistance);
            View view;
            view.forward = glm::normalize(centre - eye);
            const glm::vec3 right = glm::normalize(glm::cross(view.forward, up));
            const glm::vec3 down = glm::cross(view.forward, right);
            view.rotation = glm::transpose(glm::mat3(right, down, view.forward));
            view.translation = -(view.rotation * eye);
            view.focal = static_cast<float>(kViewSize) / (2.0f * std::tan(kHalfFov));
            views.push_back(view);
        }
    }
    return views;
}

//Renders scene into image (EWA splatting, front to back, as the viewer blends). The image's
//buffers must already hold kViewSize^2 entries and projected room for every splat, so this
//never allocates (it runs on worker threads).
void RenderView(const View& view, const std::vector<SplatVertex>& scene, const std::vector<glm::mat3>& covariances,
                std::vector<Projected>& projected, Image& image) {
    std::fill(image.rgb.begin(), image.rgb.end(), glm::vec3(0.0f));
    std::fill(image.depth.begin(), image.depth.end(), 0.0f);
    std::fill(image.coverage.begin(), image.coverage.end(), 0.0f);
    std::fill(image.transmittance.begin(), image.transmittance.end(), 1.0f);

    const float half = static_cast<float>(kViewSize) * 0.5f;
    projected.clear();
    for (uint32_t i = 0; i < scene.size(); ++i) {
        const glm::vec3 x = view.rotation * scene[i].position + view.translation;
        if (x.z <= 0.05f) continue;
        const glm::mat3 cov = view.rotation * covariances[i] * glm::transpose(view.rotation);
        //Projection Jacobian rows (glm is column-major: J[col][row])
        const float fz = view.focal / x.z;
        const glm::vec3 j0(fz, 0.0f, -fz * x.x / x.z);
        const glm::vec3 j1(0.0f, fz, -fz * x.y / x.z);
        const float xx = glm::dot(j0, cov * j0) + 0.3f;
        const float xy = glm::dot(j0, cov * j1);
        const float yy = glm::dot(j1, cov * j1) + 0.3f;
        const float det = xx * yy - xy * xy;
        if (!(det > 1e-12f)) continue;
        const float mid = 0.5f * (xx + yy);
        const float largest = mid + std::sqrt(std::max(0.0f, mid * mid - det));
        const int radius = static_cast<int>(std::ceil(3.0f * std::sqrt(largest)));
        if (radius > kMaxFootprint) continue;
        const float u = fz * x.x + half;
        const float v = fz * x.y + half;
        if (u + static_cast<float>(radius) < 0.0f || v + static_cast<float>(radius) < 0.0f ||
            u - static_cast<float>(radius) >= static_cast<float>(kViewSize) ||
            v - static_cast<float>(radius) >= static_cast<float>(kViewSize)) {
            continue;
        }
        projected.push_back({ u, v, yy / det, -xy / det, xx / det, x.z, radius, i });
    }
    std::sort(projected.begin(), projected.end(), [](const Projected& l, const Projected& r) { return l.depth < r.depth; });

    for (const Projected& p : projected) {
        const SplatVertex& s = scene[p.index];
        const int cx = static_cast<int>(p.u);
        const int cy = static_cast<int>(p.v);
        const int x0 = std::max(0, cx - p.radius), x1 = std::min(kViewSize - 1, cx + p.radius);
        const int y0 = std::max(0, cy - p.radius), y1 = std::min(kViewSize - 1, cy + p.radius);
        for (int y = y0; y <= y1; ++y) {
            const float dy = static_cast<float>(y) + 0.5f - p.v;
            for (int x = x0; x <= x1; ++x) {
                const size_t at = static_cast<size_t>(y) * kViewSize + x;
                float& transmittance = image.transmittance[at];
                if (transmittance < kOpaque) continue;
                const float dx = static_cast<float>(x) + 0.5f - p.u;
                const float power = 0.5f * (p.a * dx * dx + 2.0f * p.b * dx * dy + p.c * dy * dy);
                const float alpha = std::min(0.99f, s.alpha * std::exp(-power));
                if (alpha < kMinAlpha) continue;
                const float weight = alpha * transmittance;
                image.rgb[at] += weight * s.color;
                image.depth[at] += weight * p.depth;
                image.coverage[at] += weight;
                transmittance *= 1.0f - alpha;
            }
        }
    }
}

} // namespace

void BakeSplatColors(const std::vector<SplatVertex>& scene, std::vector<SplatVertex>& targets,
                     const std::vector<float>& reach) {
    if (scene.empty() || targets.empty() || reach.size() != targets.size()) return;

    glm::vec3 centre(0.0f);
    float radius = 1.0f;
    ModelBounds(scene, centre, radius);
    const std::vector<View> views = BakeViews(centre, radius);

    std::vector<glm::mat3> covariances(scene.size());
    for (size_t i = 0; i < scene.size(); ++i) {
        const glm::mat3 m = glm::mat3_cast(ToQuat(scene[i].rotation)) * glm::mat3(
            scene[i].scale.x, 0.0f, 0.0f, 0.0f, scene[i].scale.y, 0.0f, 0.0f, 0.0f, scene[i].scale.z);
        covariances[i] = m * glm::transpose(m);
    }
    //Each target's flat side: the rotation column of its smallest scale.
    std::vector<glm::vec3> normals(targets.size());
    for (size_t i = 0; i < targets.size(); ++i) {
        const glm::vec3& sc = targets[i].scale;
        const int thin = sc.x <= sc.y ? (sc.x <= sc.z ? 0 : 2) : (sc.y <= sc.z ? 1 : 2);
        normals[i] = glm::normalize(glm::mat3_cast(ToQuat(targets[i].rotation))[thin]);
    }

    const unsigned threadCount = std::clamp(std::thread::hardware_concurrency(), 1u, 8u);
    std::vector<std::vector<glm::vec4>> sums(threadCount, std::vector<glm::vec4>(targets.size(), glm::vec4(0.0f)));
    const float minTolerance = 0.004f * radius;
    const float half = static_cast<float>(kViewSize) * 0.5f;

    //Every buffer is allocated here, before the threads start: running out of memory inside
    //one would end the program, while here std::bad_alloc reaches the export's handler.
    const auto pixels = static_cast<size_t>(kViewSize) * kViewSize;
    std::vector<std::vector<Projected>> projectedPerThread(threadCount);
    std::vector<Image> images(threadCount);
    for (unsigned t = 0; t < threadCount; ++t) {
        projectedPerThread[t].reserve(scene.size());
        images[t].rgb.resize(pixels);
        images[t].depth.resize(pixels);
        images[t].coverage.resize(pixels);
        images[t].transmittance.resize(pixels);
    }

    auto work = [&](unsigned thread) {
        std::vector<Projected>& projected = projectedPerThread[thread];
        Image& image = images[thread];
        std::vector<glm::vec4>& sum = sums[thread];
        for (size_t v = thread; v < views.size(); v += threadCount) {
            const View& view = views[v];
            RenderView(view, scene, covariances, projected, image);
            for (size_t i = 0; i < targets.size(); ++i) {
                const glm::vec3 x = view.rotation * targets[i].position + view.translation;
                if (x.z <= 0.05f) continue;
                const float u = view.focal * x.x / x.z + half;
                const float w = view.focal * x.y / x.z + half;
                if (!(u >= 0.0f && w >= 0.0f && u < static_cast<float>(kViewSize) && w < static_cast<float>(kViewSize))) continue;
                const size_t at = static_cast<size_t>(w) * kViewSize + static_cast<size_t>(u);
                const float coverage = image.coverage[at];
                if (coverage < 0.5f) continue;
                //On the visible surface: the splat sits near the depth the render shows there.
                const float tolerance = std::max(2.5f * reach[i], minTolerance);
                if (std::abs(x.z - image.depth[at] / coverage) > tolerance) continue;
                const float weight = 0.2f + std::abs(glm::dot(normals[i], view.forward));
                sum[i] += glm::vec4(image.rgb[at] / coverage * weight, weight);
            }
        }
    };
    std::vector<std::thread> threads;
    threads.reserve(threadCount);
    unsigned started = 1;
    try {
        for (; started < threadCount; ++started) threads.emplace_back(work, started);
    } catch (const std::system_error&) {
        //Couldn't start another thread: this one does that share of the views too.
    }
    for (unsigned t = started; t < threadCount; ++t) work(t);
    work(0);
    for (std::thread& t : threads) t.join();

    for (size_t i = 0; i < targets.size(); ++i) {
        glm::vec4 total(0.0f);
        for (const std::vector<glm::vec4>& sum : sums) total += sum[i];
        if (total.w > 0.0f) targets[i].color = glm::clamp(glm::vec3(total) / total.w, 0.0f, 1.0f);
    }
}
