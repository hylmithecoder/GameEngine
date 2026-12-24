#pragma once
// Visual references for generated characters: pictures (concept art) or a 3D
// model (.vrm/.glb/.gltf/.fbx/.pmx/.obj) the character should end up looking like.
//
// They live next to the character, in <character folder>/reference/:
//   front.png side.png back.png face.png face_side.png   the available views
//   reference.json                         where each one came from
// A 3D model is only rendered into those pictures, never copied.
//
// Comparisons draw the baked character with the same software rasterizer,
// camera and light as model references. No Vulkan or UI dependency.
#include "CharacterFaceShape.hpp"
#include <array>
#include <glm/glm.hpp>
#include <map>
#include <memory>
#include <string>
#include <vector>

namespace ilmeee::chargen {

// front, side, back, face, face_side: file stems and display order.
const std::vector<std::string> &ReferenceViews();

struct ReferenceView {
  std::string kind;   // "model" | "image" | "style" (built-in face)
  std::string source; // file name it came from (no folder: projects are shared)
};
struct CharacterReference {
  std::map<std::string, ReferenceView> views; // only views whose picture exists
  FaceShape face;       // of the reference model; not Valid() for pictures
  std::string faceNote; // why there is no face shape
};

struct ReferenceInput {
  std::string model;                         // "" = none; fills every view
  // Built-in face: a folder with <id>_face.png and <id>_face_side.png, and its
  // shape. Fills the face views, instead of a model.
  std::string styleId, styleFolder;
  FaceShape styleShape;
  float frontYaw = 0.0f;                     // degrees, for models not facing +Z
  std::map<std::string, std::string> images; // view -> path, wins over the model
  // x, y, width, height as 0..1 of the front image, used as the face view.
  bool hasFaceCrop = false;
  std::array<float, 4> faceCrop{};
  bool clear = false; // forget the previous reference first
};

struct ReferencePicture {
  std::string view;
  int width = 0, height = 0;
  std::vector<unsigned char> png;
};

// <folder of the character's model>/reference
std::string ReferenceDirForAsset(const std::string &modelPath);
CharacterReference LoadCharacterReference(const std::string &referenceDir);

// A model seen through the reference cameras, for looking and for pointing.
class CharacterViewer {
public:
  static constexpr int kSize = 640; // pictures are square

  // "closeup" looks at a free spot; the other views frame themselves.
  struct Closeup {
    glm::vec3 center{0.0f};
    float size = 0.3f; // metres across the picture
    float yaw = 0.0f, pitch = 0.0f;
  };
  // Reference views plus face_quarter and closeup.
  static const std::vector<std::string> &Views();

  CharacterViewer();
  ~CharacterViewer();
  bool Load(const std::string &modelPath, float frontYaw, std::string &error);
  // RGBA8, kSize x kSize, cel shaded. hideHair: without Hair and Accessory.
  std::vector<unsigned char> Render(const std::string &view, const Closeup *closeup = nullptr,
                                    bool hideHair = false, bool transparent = false);
  // Not Valid() (see `why`) if the model has no recognizable face.
  const FaceShape &Face(std::string *why = nullptr) const;
  // The character under the outline of the reference in red. Body views: the
  // whole silhouette. Views straight at the face or its side: the bare face,
  // scaled to the same eye line and chin, on the character without hair.
  // Empty if the reference has no outline for this view.
  std::vector<unsigned char> RenderOverlay(const std::string &referenceDir, const std::string &view,
                                           const Closeup *closeup = nullptr);
  // The bare head with its proportions drawn in: view face or face_side.
  std::vector<unsigned char> RenderProportions(const std::string &view);
  // The surface point at x, y (0..1 from the top left of that picture), looking
  // only at the given materials (all if empty). False if there is nothing.
  bool Pick(const std::string &view, const Closeup *closeup, float x, float y,
            const std::vector<std::string> &materials, glm::vec3 &out) const;

private:
  struct Impl;
  std::unique_ptr<Impl> impl_;
};

// Pictures side by side (four as two rows): cells are {label, kSize x kSize pixels}.
ReferencePicture JoinPictures(
    const std::string &view,
    const std::vector<std::pair<std::string, std::vector<unsigned char>>> &cells);
// The stored reference as such a cell; empty if there is none for the view.
std::vector<unsigned char> ReferenceCell(const std::string &referenceDir, const std::string &view);

// Everything is read and rendered before anything on disk changes.
bool SetCharacterReference(const std::string &referenceDir, const ReferenceInput &input,
                           CharacterReference &out, std::string &error);

struct CompareOptions {
  std::vector<std::string> views; // empty = every view that has a reference
  bool overlay = true;            // add a cell with the outline of the reference
  bool hideHair = false;          // on the character
};
struct ReferenceComparison {
  // One per view: reference | character | overlay.
  std::vector<ReferencePicture> pictures;
  nlohmann::json faceShape; // CompareFaceShapes, null if there is none
  std::string note;         // why not
};
bool CompareCharacterReference(const std::string &modelPath, const std::string &referenceDir,
                               const CompareOptions &options, ReferenceComparison &out,
                               std::string &error);
// The measured proportions in face heights, for people and agents to read.
nlohmann::json FaceProportions(const FaceShape &shape);
// Why reference and character cannot be compared by numbers, "" if they can.
std::string FaceShapeProblem(const CharacterReference &reference, const CharacterViewer &character);

} // namespace ilmeee::chargen
