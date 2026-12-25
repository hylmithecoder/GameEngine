#pragma once
// Moving between scenes: finding a project's scene/cinematic files by name,
// and the fade-out -> switch -> fade-in sequence of a scene change. No
// renderer here; SceneRuntime does the actual switch.

#include <filesystem>
#include <glm/glm.hpp>
#include <string>
#include <vector>

namespace ilmeee {

inline constexpr const char *kSceneExtension = ".ilmeeescene";
inline constexpr const char *kSceneFolder = "scenes";

// "level2", "level2.ilmeeescene" or "scenes/level2.ilmeeescene" -> the
// project-relative path "scenes/level2.ilmeeescene". Empty (with `error`)
// when there is no such file or the path leaves the project.
std::string FindProjectFile(const std::filesystem::path &root, const std::string &ref,
                            const char *folder, const char *extension,
                            std::string *error = nullptr);
inline std::string FindScene(const std::filesystem::path &root, const std::string &ref,
                             std::string *error = nullptr) {
  return FindProjectFile(root, ref, kSceneFolder, kSceneExtension, error);
}
// Every file of that kind under <root>/<folder>, project-relative, sorted;
// scenes/main.ilmeeescene comes first.
std::vector<std::string> ListProjectFiles(const std::filesystem::path &root,
                                          const char *folder, const char *extension);
inline std::vector<std::string> ListScenes(const std::filesystem::path &root) {
  return ListProjectFiles(root, kSceneFolder, kSceneExtension);
}
// "scenes/ui/menu.ilmeeescene" -> "ui/menu": the short name FindScene takes.
std::string ProjectFileName(const std::string &path, const char *folder,
                            const char *extension);
inline std::string SceneName(const std::string &path) {
  return ProjectFileName(path, kSceneFolder, kSceneExtension);
}
// A new scene/cinematic name typed by the user: letters, digits, space,
// '-', '_', '.' (no path, not hidden). False with `error` otherwise.
bool ValidProjectFileName(const std::string &name, std::string *error = nullptr);

class SceneFlow {
public:
  // Play started in `scene`.
  void Reset(const std::string &scene);
  // Change to `scene` (project-relative) with a fade of `fadeSeconds` on
  // each side; 0 switches at the end of this frame. `alpha`/`color`: what
  // already covers the screen (a cinematic that ended in white or black). A
  // second request before the switch replaces the first.
  void Request(const std::string &scene, float fadeSeconds, float alpha = 0.0f,
               const glm::vec3 &color = glm::vec3(0.0f));
  // Real time, once per frame.
  void Update(float deltaSeconds);
  // The screen is covered: switch now, then call Finish.
  bool SwitchDue() const { return phase_ == Phase::Switch; }
  const std::string &Pending() const { return pending_; }
  // `switched` false: the scene could not be loaded; fade back in.
  void Finish(bool switched);

  bool Busy() const { return phase_ != Phase::Idle; }
  bool Leaving() const { return phase_ == Phase::Out || phase_ == Phase::Switch; }
  float Fade() const { return alpha_; }
  const glm::vec3 &Color() const { return color_; }
  const std::string &Current() const { return current_; }

private:
  enum class Phase { Idle, Out, Switch, In };
  Phase phase_ = Phase::Idle;
  std::string current_, pending_;
  float seconds_ = 0.0f, alpha_ = 0.0f;
  glm::vec3 color_{0.0f};
};

} // namespace ilmeee
