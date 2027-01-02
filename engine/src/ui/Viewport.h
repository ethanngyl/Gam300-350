/*!************************************************************************
\file Viewport.h
\author Ethan Ng Yong Le
\par DP email: n.ethanyongle@digipen.edu
\par Course: csd3401f26
\par Software Engineering Project 5
\date 01-10-2026
\brief
Declares Viewport, the QOpenGLWidget 3D view. It owns the OpenGL context,
the splat renderer, the orbit camera and the ImGui stats overlay, turns Qt
mouse and keyboard events into InputManager events, and repaints
continuously (vsync paced) in place of the old GLFW main loop. Scene editing
(importing, selecting, transforming) is driven by the Qt editor panels
through renderer().
**************************************************************************/
#pragma once

// GLEW must come before any Qt OpenGL header, since those pull in gl.h.
#include <GL/glew.h>

#include "gfx/Camera.h"
#include "gfx/CropBoxRenderer.h"
#include "gfx/GridRenderer.h"
#include "Manager/InputManager.h"
#include "metrics/FrameMetrics.h"
#include "splat/CropBox.h"

#include <glm/glm.hpp>

#include <QElapsedTimer>
#include <QOpenGLWidget>
#include <QPointF>

#include <cstddef>
#include <functional>
#include <memory>
#include <vector>

class SplatModel;
class SplatRenderer;

// The 3D view. Owns the OpenGL context, the splat renderer and the ImGui
// overlay, and turns Qt input into InputManager events. Repaints
// continuously (vsync paced), replacing the old GLFW main loop.
class Viewport : public QOpenGLWidget {
public:
    explicit Viewport(QWidget* parent = nullptr);
    ~Viewport() override;

    // Engine -> Qt UI: called once per frame with the latest stats.
    std::function<void(float fps, std::size_t splatCount)> onStats;

    // Engine -> Qt UI: called once the GL context and renderer() exist.
    std::function<void()> onInitialized;

    // Engine -> Qt UI: called once when a gizmo drag ends with the model's
    // transform before and after the whole drag (not once per frame).
    std::function<void(SplatModel* model, const glm::mat4& before, const glm::mat4& after)> onTransformEdited;

    // Engine -> Qt UI: same as onTransformEdited but for the crop box.
    std::function<void(const glm::mat4& before, const glm::mat4& after)> onCropBoxEdited;

    // Engine -> Qt UI: called when the colour picker changes the splat selection of a model, with the
    // selection before and after (ascending splat indices, empty = none).
    std::function<void(int modelIndex, const std::vector<uint32_t>& before, const std::vector<uint32_t>& after)> onColorSelectionEdited;

    // Engine -> Qt UI: called when a gizmo drag on the colour picker selection ends, with the world-space
    // transform the drag applied (new * inverse(old)). The callback bakes it into the splats.
    std::function<void(const glm::mat4& deltaWorld)> onColorSelectionMoved;

    // True while splats of the selected model are selected by the colour picker (the gizmo moves them
    // and Delete removes them). False while the crop box is up, it owns the selection then.
    bool hasColorSelection();
    // Drops the selection of the selected model (colour picker or crop box) as an undo step.
    void clearColorSelection();

    // The colour picker: on or off (T), how far apart two colours (RGB distance, 0..1 per channel) may be to
    // count as the same, and the colour of the last splat clicked (false until one was).
    void SetColorPickActive(bool active);
    bool colorPickActive() const { return m_colorPickActive; }
    void setColorTolerance(float tolerance) { m_pickTolerance = tolerance; }
    // On: a click selects only the splats of that colour that are joined to the clicked one through a chain of
    // neighbouring splats, instead of every splat of that colour in the model.
    void setNeighboursOnly(bool on) { m_neighboursOnly = on; }
    bool pickedColor(glm::vec3& color) const { color = m_pickedColor; return m_hasPickedColor; }

    // Qt UI -> ImGui: whether the ImGui "Engine Stats" overlay is drawn.
    void setShowImGuiStats(bool show) { m_showImGuiStats = show; }

    // Qt UI -> viewport: whether the ground grid, axes and coordinate labels are drawn.
    void setShowGrid(bool show) { m_showGrid = show; }

    // Qt UI -> viewport: whether dragging the move gizmo snaps the position to the grid lines.
    void setSnapToGrid(bool on) { m_snapToGrid = on; }

    // The scene renderer the editor panels operate on. Null until the GL
    // context exists (i.e. before the widget is first shown).
    SplatRenderer* renderer() const { return m_renderer.get(); }

    // The crop box. While it is active the gizmo edits it instead of the selected model.
    CropBox& cropBox() { return m_cropBox; }
    //True while a gizmo drag or key nudge is in flight, its move is only committed once it ends
    bool isBoxEditInProgress() const { return m_gizmoWasUsing || m_nudgeActive; }

    // Moves the orbit camera's pan target back to where it started.
    void recenterCamera() { m_camera.ResetPosition(); }

    // Frame metrics, for starting / stopping a recording from the editor.
    FrameMetrics& metrics() { return m_metrics; }
    //Draws one frame now and waits for the GPU to finish it, instead of waiting for the next vsync.
    //Let the stress tests time work that the renderer defers to its next Draw (e.g. uploads).
    void RenderFrameBlocking();

protected:
    void initializeGL() override;
    void paintGL() override;

    void mousePressEvent(QMouseEvent* event) override;
    void mouseReleaseEvent(QMouseEvent* event) override;
    void mouseMoveEvent(QMouseEvent* event) override;
    void wheelEvent(QWheelEvent* event) override;
    void keyPressEvent(QKeyEvent* event) override;
    void keyReleaseEvent(QKeyEvent* event) override;
    void focusInEvent(QFocusEvent* event) override;
    void focusOutEvent(QFocusEvent* event) override;
    // Keep Tab for ImGui instead of Qt's focus chain.
    bool focusNextPrevChild(bool) override { return false; }

private:
    void BindInputs();
    void DrawImGui(float fps);
    //Red "REC" timer with the running average fps and drops, top left, while a metrics recording runs
    void DrawRecordingIndicator();
    //Grid overlay: unit numbers along the X and Z axes, an XYZ direction marker in the
    //bottom left corner, and a drop line + coordinates for the selected model
    void DrawGridLabels(const glm::mat4& view, const glm::mat4& proj);
    //World position of the middle of a model's splats (per-axis median, the same point the local
    //build pipeline centres models on), so a raw .ply with an identity transform is still marked
    //where it draws. Cached for one model; recomputed when its splat data changes.
    glm::vec3 ModelCentre(const SplatModel& model);
    //Top right row of tool buttons, active tool is highlighted
    void DrawToolButtons();
    //Draws the gizmo on the crop box if it is active, otherwise on the selected model, and writes drags back to it.
    void DrawGizmo(const glm::mat4& view, const glm::mat4& proj);
    //Reports the drag in progress to the edit callbacks and clears the drag state
    void FinishGizmoDrag(SplatModel* model, bool editingBox, bool editingSel);
    //Puts the selection gizmo (m_selPivot) at the middle of the picker's selected splats. Only recomputes when
    //the selection or where its splats are has changed. False if the selection doesn't fit the model.
    bool UpdateSelectionPivot(const SplatModel& model);

    //Arrow key nudges the crop box while it is open, otherwise nudge the selected model
    //A burst of nudges (1 key held down, or several keys in a row) is one undo step traccked
    //direction is the world-space direction the key moves the target
    void Nudge(InputManager::INPUT_TYPE type, const glm::vec3& direction);
    //Reports the finished burst to onTransformEdited
    void FinishNudge();
    //Tells the frame metrics what the user is doing this frame (drag, nudge, camera, idle)
    void ReportMetricsActivity();

    //Colour picker: selects every splat of the selected model whose colour matches the splat under
    //the cursor (same highlight as the crop box selection). Clicking empty space clears it.
    //add (Shift held) keeps the current selection and adds the new colour to it, and empty space does nothing.
    void PickColorAt(const QPointF& pos, bool add);
    bool m_colorPickActive = false;
    float m_pickTolerance = 0.08f;
    bool m_neighboursOnly = false;
    glm::vec3 m_pickedColor = glm::vec3(0.0f);
    bool m_hasPickedColor = false;
    bool m_colorPickSelecting = false; //The renderer's current selection came from the picker

    Camera m_camera;
    InputManager m_input;
    std::unique_ptr<SplatRenderer> m_renderer; // created once the GL context exists
    bool m_glInitialized = false;

    QElapsedTimer m_frameTimer;
    bool m_showImGuiStats = true;
    //Frame timing and frame drop logging (Console + CSV in the user data folder)
    FrameMetrics m_metrics;
    std::vector<float> m_frameTimePlot; //Scratch buffer for the overlay's frame time graph

    // Mouse drags are forwarded to the engine only if they started outside ImGui.
    bool m_leftHeld = false;
    bool m_rightHeld = false;
    QPointF m_lastMousePos;

    //Gizmo drag in progress the model
    bool m_gizmoWasUsing = false;
    //Tool the drag started with, swapping tool ends the drag
    InputManager::TOOL_MODE m_dragToolMode = InputManager::TRANSLATE;
    //The drag was ended early by a tool swap, the gizmo ignores the mouse until the button is released
    bool m_gizmoLocked = false;
    //Model being dragged
    SplatModel* m_dragModel = nullptr;
    //Orginal location of dragged model (or of the crop box if m_dragIsCropBox)
    glm::mat4 m_dragBefore = glm::mat4(1.0f);
    //The drag in progress is moving the crop box, not a model
    bool m_dragIsCropBox = false;
    //The crop box drag also carries the confirmed splat selection along
    bool m_dragMovesContents = false;
    //The drag in progress is moving the colour picker selection (also sets m_dragMovesContents)
    bool m_dragIsSelection = false;

    //Gizmo of the colour picker selection: a world-space transform at the middle of the selected splats.
    //Dragging it only previews the move, the splats change when the drag ends.
    glm::mat4 m_selPivot = glm::mat4(1.0f);
    struct SelPivotKey {
        bool valid = false;
        const SplatModel* model = nullptr;
        std::size_t count = 0;
        glm::vec3 first = glm::vec3(0.0f); //World position of the first and last selected splat
        glm::vec3 last = glm::vec3(0.0f);
    };
    SelPivotKey m_selKey;

    //Nudge burst in progress: what is being nudged and where it started, and how many nudge keys are down
    bool m_nudgeActive = false;
    bool m_nudgeIsCropBox = false;       //The burst moves the crop box, not m_nudgeModel
    bool m_nudgeMovesContents = false;   //...and carries the confirmed splat selection with it
    SplatModel* m_nudgeModel = nullptr;
    glm::mat4 m_nudgeBefore = glm::mat4(1.0f); //Transform of the model (or crop box) when the burst started
    int m_nudgeKeysDown = 0;

    CropBox m_cropBox;
    std::unique_ptr<CropBoxRenderer> m_cropBoxRenderer; // created once the GL context exists

    std::unique_ptr<GridRenderer> m_gridRenderer; // created once the GL context exists
    bool m_showGrid = true;
    bool m_snapToGrid = false;

    //ModelCentre cache. The data pointer, count and end points catch a re-trim or reload.
    struct CentreCache {
        const SplatModel* model = nullptr;
        const void* data = nullptr;
        std::size_t count = 0;
        glm::vec3 first = glm::vec3(0.0f);
        glm::vec3 last = glm::vec3(0.0f);
        glm::vec3 localCentre = glm::vec3(0.0f);
    };
    CentreCache m_centreCache;
};
