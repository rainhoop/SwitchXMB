#pragma once
// 3D scenes of PS3 themes: models, pictures, a camera and the compiled script
// that moves them. The importer (p3t.cpp) writes everything into one file in
// the folder of the theme; here it is read and kept moving. Knows nothing
// about graphics: launcher_impl.cpp gives the models to the renderer.

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace xmb {

constexpr const char* kSceneFile = "/background.scene";

struct SceneVertex {
  float x = 0.0f, y = 0.0f, z = 0.0f;
  float nx = 0.0f, ny = 0.0f, nz = 0.0f;
  float u = 0.0f, v = 0.0f;
};

struct SceneMesh {
  std::vector<SceneVertex> vertices;
  std::vector<std::uint16_t> indices;
};

struct ScenePicture {
  int width = 0;
  int height = 0;
  int format = 0;  // as in MovingPicture
  bool repeat = true;
  std::vector<std::uint8_t> data;
};

// What a property of an actor, the camera or a light is made of.
using Four = std::array<float, 4>;

struct SceneActor {
  std::string id;
  int model = -1;
  int picture = -1;
  bool see_through = false;  // blended by the picture's own transparency
  bool writes_depth = true;
  bool lit = false;
  Four position{};
  Four rotation{};  // radians
  Four scale{1.0f, 1.0f, 1.0f, 0.0f};
  Four color{1.0f, 1.0f, 1.0f, 1.0f};
  Four uv_offset{};
  Four uv_scale{1.0f, 1.0f, 0.0f, 0.0f};
};

struct SceneCamera {
  std::string id;
  Four position{};
  Four direction{0.0f, 0.0f, -1.0f, 0.0f};
  Four up{0.0f, 1.0f, 0.0f, 0.0f};
  float angle = 0.8f;   // vertical, radians
  float height = 0.0f;  // > 0: without perspective, this many units high
  float near_plane = 0.1f;
  float far_plane = 1000.0f;
};

struct SceneLight {
  bool on = false;
  Four color{1.0f, 1.0f, 1.0f, 0.0f};
  Four position{};
  float fading = 1.0f;
};

struct SceneData {
  std::vector<ScenePicture> pictures;
  std::vector<SceneMesh> meshes;
  std::vector<std::vector<int>> models;  // the meshes of each
  std::vector<SceneActor> actors;
  SceneCamera camera;
  SceneLight light;
  std::vector<std::uint8_t> script;
};

// A model as Sony's EDGE tools store it. Adds its parts to `out`.
bool read_edge_model(const std::uint8_t* data, std::size_t size, std::vector<SceneMesh>& out);

bool write_scene(const std::string& path, const SceneData& scene);
bool read_scene(const std::string& path, SceneData& out);  // may throw std::bad_alloc

// Runs the script of a scene: a small machine for the byte code (VSMX) that
// the theme tool of the PS3 makes of JavaScript. The script reaches the actors
// and the camera, timers, Math and nothing else.
class SceneScript {
 public:
  SceneScript();
  ~SceneScript();
  SceneScript(const SceneScript&) = delete;
  SceneScript& operator=(const SceneScript&) = delete;

  // Runs the script once from top to bottom. `scene` stays where it is.
  bool start(SceneData& scene);
  void update(double seconds);
  [[nodiscard]] const std::string& problem() const;  // why it stopped, "" = it runs

 private:
  struct Impl;
  std::unique_ptr<Impl> impl_;
};

// Column by column, as OpenGL takes them.
using Matrix = std::array<float, 16>;
Matrix scene_view(const SceneCamera& camera, float aspect);
Matrix actor_matrix(const SceneActor& actor);
Matrix multiply(const Matrix& a, const Matrix& b);

}  // namespace xmb
