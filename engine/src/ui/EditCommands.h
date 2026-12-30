/*!************************************************************************
\file EditCommands.h
\brief
Declares the undoable editor commands. Each one is a QUndoCommand that
stores only the values its edit touches (before and after) and is pushed onto MainWindow's QUndoStack.
Push calls redo() straight away, so the edit is applied by the command itself
**************************************************************************/
#pragma once

#include "splat/SplatData.h"
#include "splat/SplatTrimmer.h"

#include <glm/glm.hpp>

#include <QElapsedTimer>
#include <QUndoCommand>

#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

class SplatModel;
class SplatRenderer;
struct CropBox;

//Transforms a model
//Stores its transform before and after
//The model must outlive the command
//MainWindow clears the undo stack when a model is removed from the scene for now
class MoveModelCommand : public QUndoCommand {
public:
    //mergeable commands (inspector spin-box steps) that follow each other closely on the same model
    //collapse into one undo step, like a gizmo drag
    MoveModelCommand(SplatModel* model, const glm::mat4& before, const glm::mat4& after, QUndoCommand* parent = nullptr,
                     bool mergeable = false);

    void undo() override;
    void redo() override;
    int id() const override { return m_mergeable ? kMergeId : -1; }
    bool mergeWith(const QUndoCommand* other) override;

private:
    static constexpr int kMergeId = 1001;
    SplatModel* m_model;
    glm::mat4 m_before;
    glm::mat4 m_after;
    bool m_mergeable;
    QElapsedTimer m_lastEdit; //Time since this step was created or last extended
};

//Loads/Unloads a model
//Loads from their path NOT saving the entire model
//Saves the path and their data
class LoadModelCommand : public QUndoCommand {
public:
    LoadModelCommand(SplatModel* model, const std::string& before, const std::string& after, QUndoCommand* parent = nullptr);

    void undo() override;
    void redo() override;

private:
    SplatModel* m_model;
    std::string m_before;
    std::string m_after;
};

//Renames a modle
class RenameModelCommand : public QUndoCommand {
public:
    RenameModelCommand(SplatModel* model, const std::string& before, const std::string& after, QUndoCommand* parent = nullptr);

    void undo() override;
    void redo() override;

private:
    SplatModel* m_model;
    std::string m_before;
    std::string m_after;
};

//Transforms the crop box
//Stores its transform before and after
//The box must outlive the command
class MoveCropBoxCommand : public QUndoCommand {
public:
    MoveCropBoxCommand(CropBox* box, const glm::mat4& before, const glm::mat4& after, QUndoCommand* parent = nullptr);

    void undo() override;
    void redo() override;

private:
    CropBox* m_box;
    glm::mat4 m_before;
    glm::mat4 m_after;
};

//Removes the splats a keep mask marks with 0
//Only the removed splats and their positions in the list are stored, not a second copy of the model
//The model and renderer must outlive the command
class RemoveSplatsCommand : public QUndoCommand {
public:
    //Mask is 1 = keep, 0 = remove, one entry per current splat of the model
    RemoveSplatsCommand(SplatRenderer* renderer, SplatModel* model, const std::vector<uint8_t>& keepMask, QUndoCommand* parent = nullptr);

    size_t RemovedCount() const { return m_removed.size(); }

    void undo() override;
    void redo() override;

private:
    SplatRenderer* m_renderer;
    SplatModel* m_model;
    std::vector<uint32_t> m_indices;   //Ascending positions the removed splats had before removal
    std::vector<SplatVertex> m_removed; //The removed splats, in the same order as m_indices
};

//Removes a whole model from the scene, and puts it back on undo
//Redo copies everything needed to rebuild the model (splats, untrimmed original, trim values, name,
//transform, hidden flag) and then removes it. Undo adds it back at the end of the scene list and selects it.
//The restored model is a new object, so commands that pointed at the old one would dangle:
//clear the undo stack before pushing this. The renderer must outlive the command.
class DeleteModelCommand : public QUndoCommand {
public:
    //beforeRemove runs just before the model is freed, so the caller can drop pointers to it (inspector, crop box)
    DeleteModelCommand(SplatRenderer* renderer, SplatModel* model, std::function<void()> beforeRemove,
                       QUndoCommand* parent = nullptr);

    void undo() override;
    void redo() override;

private:
    SplatRenderer* m_renderer;
    SplatModel* m_model; //The live model while it's in the scene, nullptr while it's deleted
    std::function<void()> m_beforeRemove;

    //Saved while the model is deleted, emptied again once it's restored
    std::vector<SplatVertex> m_splats;
    std::vector<SplatVertex> m_original; //Empty if the model kept no separate untrimmed copy
    std::shared_ptr<const SplatShTable> m_sh; //The model's view-dependent colour, null if none
    std::string m_name;
    glm::mat4 m_transform = glm::mat4(1.0f);
    TrimData m_trimData{};
    bool m_trimmed = false;
    bool m_hidden = false;
};

//Changes which splats of a model are selected (the colour picker), nothing in the splat data
//Stores the selection before and after as ascending splat indices, empty = nothing selected
//The renderer must outlive the command, MainWindow clears the undo stack when a model is removed
class SelectSplatsCommand : public QUndoCommand {
public:
    SelectSplatsCommand(SplatRenderer* renderer, int modelIndex, std::vector<uint32_t> before,
                        std::vector<uint32_t> after, QUndoCommand* parent = nullptr);

    void undo() override;
    void redo() override;

private:
    void Apply(const std::vector<uint32_t>& indices);

    SplatRenderer* m_renderer;
    int m_modelIndex;
    std::vector<uint32_t> m_before;
    std::vector<uint32_t> m_after;
};

//Replaces some of a model's splats with edited versions (moved, rotated or scaled)
//Stores the affected splats before and after, so undo restores them exactly
//The model and renderer must outlive the command
class MoveSplatsCommand : public QUndoCommand {
public:
    //Applies deltaModel (a model-space transform) to the splats at the given ascending indices when redone
    MoveSplatsCommand(SplatRenderer* renderer, SplatModel* model, const std::vector<uint32_t>& indices,
                      const glm::mat4& deltaModel, QUndoCommand* parent = nullptr);

    void undo() override;
    void redo() override;

private:
    void Write(const std::vector<SplatVertex>& values);

    SplatRenderer* m_renderer;
    SplatModel* m_model;
    std::vector<uint32_t> m_indices;
    std::vector<SplatVertex> m_before;
    std::vector<SplatVertex> m_after;
};
