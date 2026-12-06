/******************************************************************************
 * File:        SplatLoader.h
 * Project:     Genesis
 * Author(s):	Ethan Ng Yong Le   (Primary, 60%)  - Created base logic/function
 *              Clement Ang Yang Ying   (Secondary, 40%) - Updated function with gausian splat
 *
 *
 * Description:
 * This file contains the declaration for the function LoadSplatPly, which loads a .ply file
 *
 * Copyright 2026 DigiPen Institute of Technology Singapore.
 * All rights reserved.
 ******************************************************************************/
#include "SplatLoader.h"

#include <happly.h>

#include <glm/gtc/packing.hpp>

#include <algorithm>
#include <cmath>
#include <fstream>
#include <iostream>
#include <istream>
#include <streambuf>

namespace {

//Read-only streambuf over an existing byte range, so happly can parse it without a copy
struct MemoryStreamBuf : std::streambuf {
    MemoryStreamBuf(const unsigned char* data, size_t size) {
        char* begin = const_cast<char*>(reinterpret_cast<const char*>(data));
        setg(begin, begin, begin + size);
    }
};

//Reads the view-dependent colour (f_rest_*) into a table with one row per vertex of the file.
//Returns null if the file has none, an unexpected number of them, or there isn't memory for it
//(the model then still loads, with its base colour only).
std::shared_ptr<const SplatShTable> ReadShTable(happly::Element& vertex, size_t count) {
    size_t restCount = 0;
    for (const std::string& name : vertex.getPropertyNames()) {
        if (name.rfind("f_rest_", 0) == 0) ++restCount;
    }
    //3 colour channels x (coefficients per channel - 1): degree 1 = 3, 2 = 8, 3 = 15 per channel
    int degree = 0;
    if (restCount == 9) degree = 1;
    else if (restCount == 24) degree = 2;
    else if (restCount == 45) degree = 3;
    if (degree == 0) {
        if (restCount > 0) {
            std::cerr << "[SplatLoader] " << restCount << " f_rest properties is not a known SH degree; "
                      << "using the base colour only" << std::endl;
        }
        return nullptr;
    }

    try {
        auto table = std::make_shared<SplatShTable>();
        table->degree = degree;
        table->halfs.assign(count * SplatShTable::kHalfsPerRow, 0);
        //The file stores the channels one after another (all red coefficients, then green, then blue);
        //the table interleaves them per coefficient so the shader reads one RGB at a time
        const size_t perChannel = restCount / 3;
        for (size_t r = 0; r < restCount; ++r) {
            const std::vector<float> values = vertex.getProperty<float>("f_rest_" + std::to_string(r));
            const size_t slot = (r % perChannel) * 3 + r / perChannel;
            const size_t n = std::min(count, values.size());
            for (size_t i = 0; i < n; ++i) {
                const float value = std::isfinite(values[i]) ? values[i] : 0.0f;
                table->halfs[i * SplatShTable::kHalfsPerRow + slot] = static_cast<uint16_t>(glm::packHalf1x16(value));
            }
        }
        return table;
    } catch (const std::bad_alloc&) {
        std::cerr << "[SplatLoader] not enough memory for the view-dependent colour; "
                  << "using the base colour only" << std::endl;
        return nullptr;
    }
}

//Decodes the vertex element of an already-parsed .ply. Throws on missing properties.
//With sh, also reads the view-dependent colour (see ReadShTable).
std::vector<SplatVertex> DecodeSplats(happly::PLYData& ply, std::shared_ptr<const SplatShTable>* sh) {
    happly::Element& vertex = ply.getElement("vertex");

    std::vector<float> x = vertex.getProperty<float>("x");
    std::vector<float> y = vertex.getProperty<float>("y");
    std::vector<float> z = vertex.getProperty<float>("z");

    std::vector<float> scale0 = vertex.getProperty<float>("scale_0");
    std::vector<float> scale1 = vertex.getProperty<float>("scale_1");
    std::vector<float> scale2 = vertex.getProperty<float>("scale_2");

    //Orientation quaternion, needed by gaussian covariance matrix (square matrix)
    std::vector<float> rot0 = vertex.getProperty<float>("rot_0");
    std::vector<float> rot1 = vertex.getProperty<float>("rot_1");
    std::vector<float> rot2 = vertex.getProperty<float>("rot_2");
    std::vector<float> rot3 = vertex.getProperty<float>("rot_3");

    std::vector<float> opacity =vertex.getProperty<float>("opacity");

    std::vector<float> fDc0 = vertex.getProperty<float>("f_dc_0");
    std::vector<float> fDc1 = vertex.getProperty<float>("f_dc_1");
    std::vector<float> fDc2 = vertex.getProperty<float>("f_dc_2");

    size_t count = x.size();
    const std::shared_ptr<const SplatShTable> shTable = sh ? ReadShTable(vertex, count) : nullptr;
    //shIndex is a float, exact for whole numbers up to 2^24
    constexpr size_t kMaxShRows = size_t{ 1 } << 24;
    std::vector<SplatVertex> result;
    result.reserve(count);
    size_t skipped = 0;

    for (size_t i = 0; i < count; ++i) {
        SplatVertex v{};
        v.position = glm::vec3(x[i], y[i], z[i]);

        float avgLogScale = (scale0[i] + scale1[i] + scale2[i]) / 3.0f;
        v.pointSize = splat_decode::decodeScale(avgLogScale);

        // Full per-axis scale (log-encoded in the file) for Gaussian splat mode
        v.scale = glm::vec3(splat_decode::decodeScale(scale0[i]),
                            splat_decode::decodeScale(scale1[i]),
                            splat_decode::decodeScale(scale2[i]));

        // The position below is flipped in y ("upside down fix"), which is a reflection
        // F = diag(1,-1,1). The covariance must be reflected the same way: F R S S R^T F.
        // F R F is itself a rotation; conjugating by a reflection maps the quaternion
        // (w,x,y,z) to (w,-x,y,-z), and F S S F = S S because S is diagonal.
        glm::vec4 q = splat_decode::decodeRotation(rot0[i], rot1[i], rot2[i], rot3[i]);
        v.rotation = glm::vec4(q.x, -q.y, q.z, -q.w);

        v.color = splat_decode::decodeColor(fDc0[i], fDc1[i], fDc2[i]);
        v.alpha = splat_decode::decodeOpacity(opacity[i]);
        v.position = glm::vec3(x[i], -y[i], z[i]); //Upside down fix
        if (shTable && i < kMaxShRows) v.shIndex = static_cast<float>(i); //Row = the splat's index in the file

        //Skip splats with NaN / infinite values (a diverged training run can write some).
        //One of them makes the depth sort's range NaN and the whole model draws out of order.
        if (!std::isfinite(v.position.x) || !std::isfinite(v.position.y) || !std::isfinite(v.position.z) ||
            !std::isfinite(v.pointSize) || !std::isfinite(v.alpha)) {
            ++skipped;
            continue;
        }
        result.push_back(v);
    }

    if (skipped > 0) {
        std::cerr << "[SplatLoader] skipped " << skipped << " splat(s) with NaN or infinite values" << std::endl;
    }
    if (sh) *sh = shTable;
    return result;
}

} // namespace

std::vector<SplatVertex> LoadSplatPly(const std::string& path, std::shared_ptr<const SplatShTable>* sh) {
    if (sh) sh->reset();
    try {
        happly::PLYData ply(path);
        return DecodeSplats(ply, sh);
    } catch (const std::exception& e) {
        std::cerr << "[SplatLoader] failed to load '" << path << "': " << e.what() << std::endl;
        return {};
    }
}

std::vector<SplatVertex> LoadSplatPly(const std::filesystem::path& path, std::shared_ptr<const SplatShTable>* sh) {
    if (sh) sh->reset();
    //UTF-8 for the log (path::string() can throw on Windows for names outside the code page).
    //Copied through iterators: u8string() is std::string in C++17 but std::u8string in C++20.
    const auto utf8 = path.u8string();
    const std::string label(utf8.begin(), utf8.end());
    try {
        //Opened here (binary, wide name on Windows) and parsed from the stream, so happly
        //never sees a narrow path it can't open
        std::ifstream stream(path, std::ios::binary);
        if (!stream) {
            std::cerr << "[SplatLoader] failed to load '" << label << "': could not open the file" << std::endl;
            return {};
        }
        happly::PLYData ply(stream);
        return DecodeSplats(ply, sh);
    } catch (const std::exception& e) {
        std::cerr << "[SplatLoader] failed to load '" << label << "': " << e.what() << std::endl;
        return {};
    }
}

std::vector<SplatVertex> LoadSplatPlyFromMemory(const unsigned char* data, size_t size, const std::string& label,
                                                std::shared_ptr<const SplatShTable>* sh) {
    if (sh) sh->reset();
    try {
        MemoryStreamBuf buf(data, size);
        std::istream stream(&buf);
        happly::PLYData ply(stream);
        return DecodeSplats(ply, sh);
    } catch (const std::exception& e) {
        std::cerr << "[SplatLoader] failed to load '" << label << "': " << e.what() << std::endl;
        return {};
    }
}
