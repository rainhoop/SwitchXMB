#pragma once
// The 3D scene of a theme on the screen: read by a thread of its own, handed
// to the renderer piece by piece, then drawn into a picture of its own every
// frame. Included by launcher_impl.cpp after the renderer module.

#include "launcher/scene.hpp"
#include "log.hpp"

#include <algorithm>
#include <atomic>
#include <functional>
#include <new>
#include <thread>

namespace xmb {

class SceneStage {
 public:
  ~SceneStage() {
    if (thread_.joinable()) thread_.join();
  }

  void start(std::string path, std::function<void()> prepare) {
    state_ = State::reading;
    thread_ = std::thread([this, path = std::move(path), prepare = std::move(prepare)] {
      prepare();
      bool good = false;
      try {
        good = read_scene(path, data_) && script_.start(data_);
      } catch (const std::bad_alloc&) {
        log_line("[theme] no memory for the 3D scene");
      }
      if (!script_.problem().empty()) log_line("[theme] script of the scene: %s", script_.problem().c_str());
      state_ = good ? State::uploading : State::failed;
    });
  }

  void stop(xmb::render::renderer* gfx) {
    if (thread_.joinable()) thread_.join();
    if (gfx != nullptr) {
      for (auto& mesh : meshes_) gfx->destroy_scene_mesh(mesh);
      for (auto& picture : pictures_) gfx->destroy_texture(picture);
      gfx->destroy_render_target(target_);
    }
    meshes_.clear();
    pictures_.clear();
    data_ = {};
    shown_ = 0.0f;
    state_ = State::nothing;
  }

  [[nodiscard]] bool busy() const { return state_ == State::reading || state_ == State::uploading; }
  [[nodiscard]] const xmb::render::render_target& picture() const { return target_; }

  // Moves and draws the scene. Returns how much of it shows over the still
  // picture, 0 = nothing yet.
  float update(xmb::render::renderer& gfx, double seconds, int width, int height) {
    if (state_ == State::uploading && !upload(gfx, width, height)) {
      log_line("[theme] no memory for the 3D scene, its still picture stays");
      stop(&gfx);
      state_ = State::failed;
    }
    if (state_ != State::playing) return 0.0f;
    if (target_.width() != width || target_.height() != height) {
      gfx.destroy_render_target(target_);
      if (!gfx.create_render_target(width, height, target_) || !gfx.add_depth(target_)) {
        stop(&gfx);
        state_ = State::failed;
        return 0.0f;
      }
    }
    const double step = std::clamp(seconds, 0.0, 0.1);
    script_.update(step);
    shown_ = std::min(1.0f, shown_ + static_cast<float>(step) / 0.6f);
    draw(gfx);
    return shown_;
  }

 private:
  enum class State { nothing, reading, uploading, playing, failed };

  // One piece a frame, so that the menu does not stop.
  bool upload(xmb::render::renderer& gfx, int width, int height) {
    if (thread_.joinable()) thread_.join();
    if (pictures_.size() < data_.pictures.size()) {
      ScenePicture& from = data_.pictures[pictures_.size()];
      if (from.format != 0 && !gfx.reads_dxt()) return false;
      xmb::render::texture& into = pictures_.emplace_back();
      if (!gfx.update_texture(into, from.width, from.height, from.format, from.data.data(), from.data.size())) return false;
      if (from.repeat) gfx.tile_texture(into);
      from.data = {};
      return true;
    }
    if (meshes_.size() < data_.meshes.size()) {
      SceneMesh& from = data_.meshes[meshes_.size()];
      static_assert(sizeof(SceneVertex) == 8 * sizeof(float));
      xmb::render::scene_mesh& into = meshes_.emplace_back();
      const float* first = reinterpret_cast<const float*>(from.vertices.data());
      if (!from.indices.empty() && !gfx.create_scene_mesh({first, from.vertices.size() * 8}, from.indices, into)) return false;
      from = {};
      return true;
    }
    if (!gfx.create_render_target(width, height, target_) || !gfx.add_depth(target_)) return false;
    state_ = State::playing;
    return true;
  }

  void draw(xmb::render::renderer& gfx) {
    const Matrix view = scene_view(data_.camera, static_cast<float>(target_.width()) / static_cast<float>(target_.height()));
    const SceneLight& light = data_.light;
    const float k = 1.0f / std::max(light.fading, 0.01f);
    const float power[3] = {light.color[0] * k, light.color[1] * k, light.color[2] * k};
    const float lamp[4] = {light.position[0], light.position[1], light.position[2], light.on ? 1.0f : 0.0f};
    gfx.begin_scene(target_, view.data(), lamp, power);
    for (const SceneActor& actor : data_.actors) {
      if (actor.color[3] <= 0.004f || actor.model < 0) continue;
      const Matrix place = actor_matrix(actor);
      xmb::render::scene_draw how;
      how.model = place.data();
      how.tint = {actor.color[0], actor.color[1], actor.color[2], actor.color[3]};
      how.uv[0] = actor.uv_offset[0];
      how.uv[1] = actor.uv_offset[1];
      how.uv[2] = actor.uv_scale[0];
      how.uv[3] = actor.uv_scale[1];
      how.see_through = actor.see_through;
      how.writes_depth = actor.writes_depth;
      how.lit = actor.lit;
      const xmb::render::texture* image = actor.picture >= 0 ? &pictures_[static_cast<std::size_t>(actor.picture)] : nullptr;
      for (const int mesh : data_.models[static_cast<std::size_t>(actor.model)]) {
        gfx.draw_scene_mesh(meshes_[static_cast<std::size_t>(mesh)], image, how);
      }
    }
    gfx.end_scene();
  }

  std::thread thread_;
  std::atomic<State> state_{State::nothing};
  SceneData data_;
  SceneScript script_;
  std::vector<xmb::render::texture> pictures_;
  std::vector<xmb::render::scene_mesh> meshes_;
  xmb::render::render_target target_;
  float shown_ = 0.0f;
};

}  // namespace xmb
