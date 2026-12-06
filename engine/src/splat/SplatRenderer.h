/******************************************************************************
 * File:        SplatRenderer.h
 * Project:     Genesis
 * Author(s):	Clement Ang Yang Ying   (Primary, 90%) - Transformed class to manage/modify models and drawing them
 *              Ethan Ng Yong Le    (Secondary, 10%) - Created base class
 *
 * Description:
 * This file contains the declaration for the class SplatRenderer
 * This class stores the model data class and renders them
 * It also calls translate on them when required
 *
 * Copyright 2026 DigiPen Institute of Technology Singapore.
 * All rights reserved.
 ******************************************************************************/
#pragma once

#include "SplatData.h"
#include "SplatModel.h"
#include "../gfx/Shader.h"
#include "../Manager/InputManager.h"

#include <glm/glm.hpp>

#include <future>
#include <memory>
#include <vector>

// Renders decoded splats in one of two modes (see RenderMode):
//  - PointCloud:    flat, alpha-blended circular point sprites (no sorting, no covariance).
//  - GaussianSplat: each splat is projected to an oriented 2D Gaussian ellipse and the
//                   splats are blended back-to-front.
// Supports specifically 3DGS type .ply files (not just normal .ply)
class SplatRenderer {
public:
    enum class RenderMode {
        PointCloud,
        GaussianSplat
    };

    static constexpr int kMaxModels = 32; //Must match uModelTransforms[] size in the shader

    SplatRenderer();
    ~SplatRenderer();

    SplatRenderer(const SplatRenderer&) = delete;
    SplatRenderer& operator=(const SplatRenderer&) = delete;

    //sh: the model's view-dependent colour (from LoadSplatPly), null to draw its base colour only
    void SetSplats(const std::vector<SplatVertex>& splats, std::string splatname,
                   std::shared_ptr<const SplatShTable> sh = nullptr);
    //Removes a model and fixes up the selection; out-of-range indices are ignored
    void RemoveModel(int index);
    //Direct access for editor panels (transform, name); nullptr if out of range
    SplatModel* GetModel(int index);
    //Updates a model
    void UpdateModel(SplatModel* model, const std::vector<SplatVertex>& splats);
    //Shows or hides a model without removing it; out-of-range indices are ignored
    void SetModelHidden(int index, bool hidden);
    //The confirmed splat selection of one model: indices into its splat list, ascending.
    //Selected splats are tinted, and are the ones SetRegionPreview moves. Any change to the splat list
    //(removing, trimming) makes the indices stale, so callers clear it then.
    void SetSelection(int modelIndex, std::vector<uint32_t> indices);
    void ClearSelection();
    bool HasSelection() const { return m_selectionModel >= 0; }
    int SelectionModel() const { return m_selectionModel; }
    const std::vector<uint32_t>& Selection() const { return m_selection; }
    //Live preview of a crop box drag: the selected splats are drawn moved by deltaWorld
    //(newBox * inverse(startBox)) without touching the splat data. Cleared once the drag is baked.
    void SetRegionPreview(const glm::mat4& deltaWorld);
    void ClearRegionPreview() { m_regionModel = -1; }
    //Moves model
    void TranslateModel(SplatModel* model, const glm::vec3& delta);
    //Scale model
    void ScaleModel(SplatModel* model, const glm::vec3& delta);
    //Rotates model
    void RotateModel(SplatModel* model, const float deltaAngle, const glm::vec3& deltaAxis);
    //View and projection are passed separately because Gaussian mode needs the view-space
    //position of each splat and the projection's focal lengths, not just their product.
    void Draw(const glm::mat4& view, const glm::mat4& proj, float viewportWidthPixels,
              float viewportHeightPixels, const glm::vec3& camPos);

    void SetRenderMode(RenderMode mode) { m_renderMode = mode; }
    RenderMode GetRenderMode() const { return m_renderMode; }

    std::string GetModelName(size_t indexNum);

    size_t ModelCount() const { return m_models.size(); }
    size_t TotalCreatedCount() const { return m_totalCreatedCount; }
    size_t TotalSplatCount() const;
    size_t GetSplatCount(int modelIndex) const;

    int GetSelectedModel();
    void SelectModel(int index);

    //World-space distance of one nudge step, shared by the model nudge and the crop box nudge
    static constexpr float kNudgeStep = 0.1f;
    //Moves the selected model one step along direction (a unit world-space vector), nothing if none is selected
    void NudgeSelectedModel(const glm::vec3& direction);

private:
    void RebuildCombinedBuffer();
    //Uploads every model's SplatShTable into m_shTexture, one after another, and records where each
    //model's rows start (m_shBase) and its degree (m_shDegree). Skipped if the tables haven't changed.
    void UpdateShTexture();
    //Sends the region preview uniforms to the shader that is currently in use
    void SetRegionUniforms(const Shader& shader) const;

    //The original flat point sprite path
    void DrawPointCloud(const glm::mat4& viewProj, float viewportHeightPixels, const glm::vec3& camPos);
    //Oriented, sorted Gaussian ellipse path
    void DrawGaussian(const glm::mat4& view, const glm::mat4& proj, float viewportWidthPixels, float viewportHeightPixels);
    //Fills the element buffer with splat indices ordered far -> near (only re-sorts if needed)
    void SortSplatsBackToFront(const glm::mat4& view);
    //Computes the depth order into m_pendingOrder from the m_pending* snapshot, no GL (worker thread safe)
    void BuildSortOrder();
    //Publishes m_pendingOrder to the GPU and records the snapshot as the last sort, main thread only
    void ApplyPendingSort();

    RenderMode m_renderMode = RenderMode::PointCloud;

    //Gaussian sort cache, lets us skip the sort while nothing moved
    bool m_sortDirty = true;
    glm::vec3 m_lastSortPos = glm::vec3(0.0f);                //Camera position at the last sort
    glm::vec3 m_lastSortForward = glm::vec3(0.0f, 0.0f, -1.0f); //Camera forward at the last sort
    float m_lastSortRange = 1.0f;                             //Depth range (max - min) at the last sort
    std::vector<glm::mat4> m_lastSortTransforms;
    std::vector<float> m_sortKeys;          //View-space depth per splat
    std::vector<unsigned int> m_sortOrder;  //Splat indices, far to near
    std::vector<unsigned int> m_sortBucketCounts; //Counting sort scratch

    //Background sort: the snapshot the worker sorts for and the result it writes.
    //The worker only touches these, m_sortKeys and m_sortBucketCounts (and reads m_combined).
    std::future<void> m_sortFuture;
    std::vector<unsigned int> m_pendingOrder;
    glm::mat4 m_pendingView = glm::mat4(1.0f);
    std::vector<glm::mat4> m_pendingTransforms;
    glm::vec3 m_pendingPos = glm::vec3(0.0f);
    glm::vec3 m_pendingForward = glm::vec3(0.0f, 0.0f, -1.0f);
    float m_pendingRange = 1.0f;

    //Sorting Vars
    static constexpr float kSortBudgetMs = 4.0f; //Alloclated sorting time
    static constexpr int kDisableAfterFrames = 3; //How many frames overbudget to disable
    static constexpr int kReEnableAfterFrames = 120; //How many frames to reenable sorting
    static constexpr float kSortRotationCos = 0.9998f; //Re-sort once the camera turns more than ~1 degree
    static constexpr float kSortMoveFraction = 0.01f;  //Re-sort once the camera moves 1% of the scene depth
    bool m_sortEnabled = false;
    int m_framesOverBudget = 0;
    int m_framesUnderBudget = 0;

    unsigned int m_vao = 0; //Vertex Array Object, holds attributes (e.g. glVertexAttribPointer) and which vbo/ebo are bound
    unsigned int m_vbo = 0; //Vertex Buffer Object, holds splat data
    unsigned int m_ebo = 0; //Element Buffer Object, holds draw order

#ifdef CODEFINE_GLES
    //WebGL2/GLES3 has no geometry shaders, so Gaussian mode draws one instanced quad per
    //splat instead. The splat data lives in a float texture (4 texels per SplatVertex) and
    //the per-instance attribute is the sorted splat index, so sorting only re-uploads indices.
    void UploadSplatTexture();
    unsigned int m_quadVao = 0;      //Quad corners + per-instance splat index
    unsigned int m_quadVbo = 0;      //The 4 corners of the unit quad
    unsigned int m_orderVbo = 0;     //Per-instance splat index, far -> near
    unsigned int m_splatTexture = 0; //RGBA32F copy of m_combined
#endif

    //View-dependent colour (Gaussian mode only): every model's SplatShTable in one RGBA16F texture,
    //12 texels per row. Each splat's shIndex is offset by its model's m_shBase in the combined buffer.
    unsigned int m_shTexture = 0;
    //Tables in m_shTexture, per model slot (null = none). Held, so a freed table's address can't be
    //reused by a new one and be mistaken for what is already uploaded.
    std::vector<std::shared_ptr<const SplatShTable>> m_shUploaded;
    std::vector<int> m_shBase;   //First row of each model's table in m_shTexture, -1 = none
    std::vector<int> m_shDegree; //SH degree drawn for each model, 0 = base colour only
    bool m_shLoggedTooBig = false;

    size_t m_totalSplatCount = 0; //Number of models
    size_t m_totalCreatedCount = 0; //Total number of models ever created

    int m_selectedModelIndex = -1;

    //Confirmed selection (see SetSelection), off while the model index is -1
    int m_selectionModel = -1;
    std::vector<uint32_t> m_selection;

    //Region preview (see SetRegionPreview), off while the model index is -1
    int m_regionModel = -1;
    glm::mat4 m_regionDelta = glm::mat4(1.0f);   //Applied to the splat position
    glm::mat4 m_regionLinear = glm::mat4(1.0f);  //Rotation * average scale of the delta, applied to the splat's shape

    bool m_modified = true;

    std::vector<SplatVertex> m_combined; //CPU copy for sorting
    std::shared_ptr<Shader> m_shader; //Shared pointer of shader used (point cloud mode)
    std::shared_ptr<Shader> m_gaussianShader; //Shader used by Gaussian splat mode
    std::vector<std::unique_ptr<SplatModel>> m_models; //Vector storing the splat model unique ptrs
};
