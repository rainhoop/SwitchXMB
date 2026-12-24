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
#include <string>
#include <thread>

namespace xmb {

class SceneStage {
 public:
  ~SceneStage() {
    if (thread_.joinable()) thread_.join();
  }

  void start(std::string path, std::function<void()> prepare) {
    path_ = std::move(path);
    prepare_ = std::move(prepare);
    tries_ = 0;
    wait_ = 0.0;
    read();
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

  [[nodiscard]] bool busy() const { return state_ == State::reading || state_ == State::starved || state_ == State::uploading; }
  [[nodiscard]] bool reading() const { return state_ == State::reading; }
  [[nodiscard]] bool wanted() const { return state_ != State::nothing; }
  [[nodiscard]] bool playing() const { return state_ == State::playing; }
  // It was refused memory: what others can do without should not take it back.
  [[nodiscard]] bool hungry() const { return tries_ > 0 && (busy() || playing()); }
  [[nodiscard]] const xmb::render::render_target& picture() const { return target_; }

  // Moves and draws the scene. Returns how much of it shows over the still
  // picture, 0 = nothing yet. `room` frees memory after a refusal.
  float update(xmb::render::renderer& gfx, double seconds, int width, int height, const std::function<void()>& room) {
    wait_ -= std::clamp(seconds, 0.0, 0.1);
    if (wait_ <= 0.0 && (state_ == State::starved || (state_ == State::uploading && !upload(gfx, width, height)))) {
      if (tries_ >= kTries) {
        log_line("[theme] no memory for the 3D scene, its still picture stays");
        stop(&gfx);
        state_ = State::failed;
        return 0.0f;
      }
      ++tries_;
      wait_ = 0.5;
      room();
      if (state_ == State::starved) read();
    }
    if (state_ != State::playing) return 0.0f;
    if (sized_for_[0] != width || sized_for_[1] != height) {
      if (!make_target(gfx, width, height)) {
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
  enum class State { nothing, reading, starved, uploading, playing, failed };
  static constexpr int kTries = 6;

  void read() {
    if (thread_.joinable()) thread_.join();
    state_ = State::reading;
    thread_ = std::thread([this] {
      prepare_();
      bool good = false, starved = false;
      try {
        good = read_scene(path_, data_) && script_.start(data_);
      } catch (const std::bad_alloc&) {
        log_line("[theme] no memory to read the 3D scene");
        data_ = {};
        starved = true;
      }
      if (!script_.problem().empty()) log_line("[theme] script of the scene: %s", script_.problem().c_str());
      state_ = good ? State::uploading : starved ? State::starved : State::failed;
    });
  }

  // The picture it is drawn into. A smaller one is better than a scene that
  // stands still.
  bool make_target(xmb::render::renderer& gfx, int width, int height) {
    gfx.destroy_render_target(target_);
    for (const int share : {4, 3, 2}) {
      if (gfx.create_render_target(width * share / 4, height * share / 4, target_) && gfx.add_depth(target_)) {
        if (share < 4) log_line("[theme] memory is short, the 3D scene is drawn in %dx%d", target_.width(), target_.height());
        sized_for_[0] = width;
        sized_for_[1] = height;
        return true;
      }
      gfx.destroy_render_target(target_);
      if (tries_ == 0) return false;  // first others make room
    }
    return false;
  }

  // The largest piece first, while there is one place for it. One piece a frame, so that the menu does not stop.
  bool upload(xmb::render::renderer& gfx, int width, int height) {
    if (thread_.joinable()) thread_.join();
    if (!target_.valid()) return make_target(gfx, width, height);
    if (pictures_.size() < data_.pictures.size()) {
      ScenePicture& from = data_.pictures[pictures_.size()];
      if (from.format != 0 && !gfx.reads_dxt()) {
        tries_ = kTries;
        return false;
      }
      xmb::render::texture& into = pictures_.emplace_back();
      if (!gfx.update_texture(into, from.width, from.height, from.format, from.data.data(), from.data.size())) {
        pictures_.pop_back();
        return false;
      }
      if (from.repeat) gfx.tile_texture(into);
      from.data = {};
      return true;
    }
    if (meshes_.size() < data_.meshes.size()) {
      SceneMesh& from = data_.meshes[meshes_.size()];
      static_assert(sizeof(SceneVertex) == 8 * sizeof(float));
      xmb::render::scene_mesh& into = meshes_.emplace_back();
      const float* first = reinterpret_cast<const float*>(from.vertices.data());
      if (!from.indices.empty() && !gfx.create_scene_mesh({first, from.vertices.size() * 8}, from.indices, into)) {
        meshes_.pop_back();
        return false;
      }
      from = {};
      return true;
    }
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
  std::string path_;
  std::function<void()> prepare_;
  int sized_for_[2]{};  // the size asked for, the target may be smaller
  int tries_ = 0;
  double wait_ = 0.0;
};

}  // namespace xmb
