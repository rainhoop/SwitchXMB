#include "ps3_wave.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace openxmb::switch_port {

namespace {

constexpr double kPi = 3.14159265358979323846;

void bsp(double t, double* out) noexcept {
  const double s = 1.0 - t;
  const double t2 = t * t;
  const double t3 = t2 * t;
  out[0] = s * s * s / 6.0;
  out[1] = (3.0 * t3 - 6.0 * t2 + 4.0) / 6.0;
  out[2] = (-3.0 * t3 + 3.0 * t2 + 3.0 * t + 1.0) / 6.0;
  out[3] = t3 / 6.0;
}

// column-major 4x4 multiply (proj * view * model, as sim.js mul()).
void mul(const double* a, const double* b, double* out) noexcept {
  for (int c = 0; c < 4; ++c) {
    for (int r = 0; r < 4; ++r) {
      out[c * 4 + r] = a[r] * b[c * 4] + a[4 + r] * b[c * 4 + 1] +
                       a[8 + r] * b[c * 4 + 2] + a[12 + r] * b[c * 4 + 3];
    }
  }
}

// perspective(53 deg, 16:9, near, 1000), firmware 4.93 uses near = 0.1.
void projection(int firmware, double* out) noexcept {
  const double near_plane = firmware == 100 ? 9.99999975e-05 : 0.1;
  const double f = 1.0 / std::tan(53.0 * kPi / 360.0);
  const double far_plane = 1000.0;
  const double aspect = 16.0 / 9.0;
  std::memset(out, 0, sizeof(double) * 16);
  out[0] = f / aspect;
  out[5] = f;
  out[10] = (far_plane + near_plane) / (near_plane - far_plane);
  out[11] = -1.0;
  out[14] = 2.0 * far_plane * near_plane / (near_plane - far_plane);
}

void ffd_eval(int shader, double u, double v, double w, double time,
              double* out, std::size_t o) noexcept {
  double dx = 0.0;
  double dy = 0.0;
  switch (shader) {
    case 0: {
      const float a = static_cast<float>(time + 2400.0);
      const float h = a * 0.5F;
      const float t1 = a * 0.1F;
      const float t13 = a * 0.129999995F;
      dx = 0.2 * u + 1.30999994 * u * u;
      dy = (0.5 - v) * (1.0 - std::exp(-2.0 * u)) *
               std::sin(static_cast<double>(h) *
                            (1.0 - 0.800000012 * u) -
                        6.28000021 * u) +
           std::exp(-50.0 * std::pow(u - 0.833333313 *
                                             (0.2 + std::sin(static_cast<double>(t1))),
                                     2.0)) -
           0.15 * std::exp(-10.0 *
                           std::pow(u - 0.833333313 *
                                            (0.2 + std::sin(static_cast<double>(t1) + 20.0)),
                                    2.0)) +
           std::sin(15.7000008 * u - static_cast<double>(t13) - 2.0) / 4.0;
      break;
    }
    case 2:
      dx = 0.2 * u + 1.3 * u * u;
      dy = 0.24 * (1.0 + std::tanh(u - 0.5)) * (3.0 + std::sin(2.0 * time)) *
           std::exp(-time / 10000.0) *
           std::sin(7.85 * u - 2.5 * time - 1.25);
      break;
    case 3:
      dx = 1.20000005 * u * u;
      dy = (1.0 - 2.0 * v) * (1.0 - std::exp(-2.0 * u)) *
               std::sin((time / 2.0) * (1.0 - 0.8 * u) - 6.28318548 * u) +
           std::exp(-50.0 * std::pow(u - std::sin(time / 10.0), 2.0)) -
           0.15 * std::exp(-10.0 *
                           std::pow(u - std::sin(time / 10.0 + 20.0), 2.0));
      break;
    default:  // 1, the shipping shader
      dx = 0.2 * u + 1.3 * u * u - 0.15;
      dy = 0.24 * (1.0 + std::tanh(u - 0.5)) * (3.0 + std::sin(2.0 * time)) *
               std::exp(-time / 10000.0) *
               std::sin(7.85 * u - 2.5 * time - 1.25) +
           std::exp(-50.0 * std::pow(u - (5.0 / 6.0) *
                                             (0.2 + std::sin(time / 10.0)),
                                     2.0)) +
           std::sin(time / 4.0) / 2.0 + std::sin(time - 6.28 * w) / 8.0;
      break;
  }
  out[o] = dx;
  out[o + 1] = dy;
}

void ffd_pass(int shader, double time, double* out) noexcept {
  for (int k = 0; k < 4; ++k) {
    for (int j = 0; j < 4; ++j) {
      for (int i = 0; i < 8; ++i) {
        ffd_eval(shader, i / 8.0, j / 4.0, k / 4.0, time, out,
                 static_cast<std::size_t>((k * 4 + j) * 8 + i) * 2);
      }
    }
  }
}

}  // namespace

void ps3_wave::warm(int n, const ps3_wave_settings& settings) noexcept {
  cur_.fill(0.0);
  vel_.fill(0.0);
  for (std::size_t j = 0; j < kPs3WaveRopes; ++j) {
    for (std::size_t i = 0; i < kPs3WaveRopes; ++i) {
      const std::size_t o = (j * kPs3WaveRopes + i) * 4;
      cur_[o] = static_cast<double>(kPs3WaveRopes - 1 - i) *
                static_cast<double>(settings.length);
      cur_[o + 1] = 0.2;
      cur_[o + 2] = 0.2 + 0.01 * static_cast<double>(j);
      cur_[o + 3] = 1.0;
    }
  }
  line_time_ = 0.0;
  tsm_ = 0.0;
  acc_ = 0.0;
  steps_n_ = 0;
  rng_n_ = 0;
  ffd_time_ = 0.0;
  const int steps = 36000 + 3000 * n;
  for (int k = 0; k < steps; ++k) {
    step(settings);
  }
  warm_steps_ = steps_n_;
  prev_ = cur_;
  pos_ = cur_;
  line_time_ = 0.0;
  tsm_ = 0.0;
  acc_ = 0.0;
  steps_n_ = 0;
  rng_n_ = 0;
  ffd_time_ = 0.0;
  ffd_wrap();
  ffd_w_ = 0.0;
  ffd_flag_ = false;
  build_ctrl(settings);
}

void ps3_wave::reset_clock() noexcept {
  acc_ = 0.0;
}

double ps3_wave::rnd() noexcept {
  rng_n_ = rng_n_ + 1u;
  std::uint32_t n = rng_n_;
  n = (n << 13) ^ n;
  const std::uint32_t a = n * n * 15731u + 789221u;
  const std::uint32_t v = (n * a + 1376312589u) & 0x7fffffffu;
  return 1.0 - static_cast<double>(v) / 1073741824.0;
}

void ps3_wave::spring(std::size_t a, std::size_t b, double rest,
                      double k) noexcept {
  const std::size_t ax = a * 4;
  const std::size_t bx = b * 4;
  const double dx = cur_[bx] - cur_[ax];
  const double dy = cur_[bx + 1] - cur_[ax + 1];
  const double dz = cur_[bx + 2] - cur_[ax + 2];
  const double len = std::sqrt(dx * dx + dy * dy + dz * dz);
  if (len < 1e-12) {
    return;
  }
  const double f = (len - rest) * k / len;
  vel_[ax] += dx * f;
  vel_[ax + 1] += dy * f;
  vel_[ax + 2] += dz * f;
  vel_[bx] -= dx * f;
  vel_[bx + 1] -= dy * f;
  vel_[bx + 2] -= dz * f;
}

void ps3_wave::step(const ps3_wave_settings& settings) noexcept {
  prev_ = cur_;
  const double dt = static_cast<double>(settings.timestep) * 1e-4;
  line_time_ += dt;
  if (line_time_ > 10.0) {
    line_time_ = 0.0;
    ffd_wrap();
  }
  const double k = settings.tension;
  const double rest = settings.length;
  const double kb = 10.0 * k;
  const double perturbation = settings.perturbation;
  for (std::size_t j = 0; j < kPs3WaveRopes; ++j) {
    for (std::size_t i = 0; i < kPs3WaveRopes; ++i) {
      const std::size_t idx = j * kPs3WaveRopes + i;
      if (i > 0) {
        spring(idx, idx - 1, rest, k);
      }
      if (i > 1) {
        spring(idx, idx - 2, 2.0 * rest, kb);
      }
      if (j > 0) {
        spring(idx, idx - kPs3WaveRopes, rest, k);
      }
      if (j > 1) {
        spring(idx, idx - 2 * kPs3WaveRopes, 2.0 * rest, kb);
      }
      const std::size_t o = idx * 4;
      vel_[o] += rnd() * perturbation;
      vel_[o + 1] += rnd() * perturbation;
      vel_[o + 2] += rnd() * perturbation;
    }
  }
  const double damp = static_cast<double>(settings.damping) *
                      static_cast<double>(settings.timestep);
  for (std::size_t o = 0; o + 3 < vel_.size(); o += 4) {
    for (int c = 0; c < 3; ++c) {
      cur_[o + c] += vel_[o + c] * dt;
      vel_[o + c] -= vel_[o + c] * damp;
    }
  }
  tsm_ += (line_time_ - tsm_) * 0.1;
  for (std::size_t j = 0; j < kPs3WaveRopes; ++j) {
    vel_[(j * kPs3WaveRopes) * 4] +=
        static_cast<double>(settings.timestep) * 0.02;
    const double s = static_cast<double>(j) /
                         static_cast<double>(kPs3WaveRopes) +
                     tsm_;
    const std::size_t o = (j * kPs3WaveRopes + 18) * 4;
    cur_[o] = 0.0;
    cur_[o + 1] = (std::sin(11.0 * s) * 0.5 + 0.5) *
                  static_cast<double>(settings.endY);
    cur_[o + 2] = (std::cos(15.0 * s) + 1.0) * 0.5 *
                  static_cast<double>(settings.endZ);
    cur_[o + 3] = 1.0;
    vel_[o] = 0.0;
    vel_[o + 1] = 0.0;
    vel_[o + 2] = 0.0;
    vel_[o + 3] = 0.0;
  }
  ++steps_n_;
}

void ps3_wave::ffd_wrap() noexcept {
  ffd_t_old_ = ffd_t_cur_;
  ffd_flag_ = false;
  ffd_t_cur_ = 0.0;
  ffd_w_ = 1.0;
  ffd_prev_ = ffd_cur_;
}

void ps3_wave::ffd_select(int shader) noexcept {
  if (ffd_w_ >= 0.01) {
    ffd_out_.swap(ffd_frozen_);
    ffd_flag_ = true;
  } else {
    ffd_prev_ = ffd_cur_;
  }
  ffd_cur_ = (shader < 0 || shader > 3) ? 3 : shader;
  ffd_t_old_ = ffd_t_cur_;
  ffd_w_ = 1.0;
}

void ps3_wave::ffd_samples(double time, const std::array<float, 3>& scale1,
                           const std::array<float, 3>& offset) noexcept {
  ffd_t_old_ += time - ffd_t_cur_;
  ffd_t_cur_ = time;
  ffd_pass(ffd_cur_, ffd_t_cur_, ffd_a_.data());
  const double w = ffd_w_;
  const double a = w * w * (3.0 - 2.0 * w);
  if (ffd_w_ > 0.0) {
    if (!ffd_flag_) {
      ffd_pass(ffd_prev_, ffd_t_old_, ffd_b_.data());
    }
    ffd_w_ -= 0.005;
    if (ffd_w_ <= 0.0) {
      ffd_w_ = 0.0;
      ffd_flag_ = false;
    }
  }
  const double* old = ffd_flag_ ? ffd_frozen_.data() : ffd_b_.data();
  for (std::size_t q = 0; q < 256; ++q) {
    ffd_out_[q] = ffd_a_[q] + (old[q] - ffd_a_[q]) * a;
  }
  for (std::size_t s = 0; s < 128; ++s) {
    samp_[s * 4] = ffd_out_[s * 2] * static_cast<double>(scale1[0]) +
                   static_cast<double>(offset[0]);
    samp_[s * 4 + 1] =
        ffd_out_[s * 2 + 1] * static_cast<double>(scale1[1]) +
        static_cast<double>(offset[1]);
    samp_[s * 4 + 2] = static_cast<double>(offset[2]);
    samp_[s * 4 + 3] = 1.0;
  }
  const auto cl = [](int v, int hi) { return v < 0 ? 0 : (v > hi ? hi : v); };
  for (int k = -1; k < 6; ++k) {
    for (int j = -1; j < 6; ++j) {
      for (int i = -1; i < 10; ++i) {
        const std::size_t d =
            static_cast<std::size_t>((k + 1) * 77 + (j + 1) * 11 + (i + 1)) * 4;
        const std::size_t s =
            static_cast<std::size_t>((cl(k, 3) * 4 + cl(j, 3)) * 8 + cl(i, 7)) *
            4;
        for (int c = 0; c < 4; ++c) {
          lat_[d + c] = samp_[s + c];
        }
      }
    }
  }
}

void ps3_wave::ffd_point(double x, double y, double z,
                         const std::array<float, 3>& scale1,
                         const std::array<float, 3>& scale2,
                         const std::array<float, 3>& offset,
                         double* out) noexcept {
  const double sx = static_cast<double>(scale1[0]);
  const double sy = static_cast<double>(scale1[1]);
  const double sz = static_cast<double>(scale1[2]);
  const double lx = (x - static_cast<double>(offset[0])) / sx;
  const double ly = (y - static_cast<double>(offset[1])) / sy;
  const double lz = (z - static_cast<double>(offset[2])) / sz;
  const auto c = [](double v) {
    return v < 0.0 ? 0.0 : (v > 0.999 ? 0.999 : v);
  };
  const double cx = c(lx) * 8.0;
  const double cy = c(ly) * 4.0;
  const double cz = c(lz) * 4.0;
  const int ix = static_cast<int>(std::floor(cx));
  const int iy = static_cast<int>(std::floor(cy));
  const int iz = static_cast<int>(std::floor(cz));
  double bx[4];
  double by[4];
  double bz[4];
  bsp(cx - ix, bx);
  bsp(cy - iy, by);
  bsp(cz - iz, bz);
  double ox = 0.0;
  double oy = 0.0;
  double oz = 0.0;
  for (int kz = 0; kz < 4; ++kz) {
    for (int ky = 0; ky < 4; ++ky) {
      const double wyz = by[ky] * bz[kz];
      const std::size_t row_base =
          static_cast<std::size_t>((iz + kz) * 77 + (iy + ky) * 11 + ix) * 4;
      for (int kx = 0; kx < 4; ++kx) {
        const double w = bx[kx] * wyz;
        const std::size_t li = row_base + static_cast<std::size_t>(kx) * 4;
        ox += w * lat_[li];
        oy += w * lat_[li + 1];
        oz += w * lat_[li + 2];
      }
    }
  }
  out[0] = (lx + ox) * static_cast<double>(scale2[0]);
  out[1] = (ly + oy) * static_cast<double>(scale2[1]);
  out[2] = (lz + oz) * static_cast<double>(scale2[2]);
}

void ps3_wave::simulate(double dt_seconds, float speed,
                        const ps3_wave_settings& settings) noexcept {
  acc_ += dt_seconds * 60.0 * static_cast<double>(speed);
  int guard = 0;
  while (acc_ > 1.0 && guard++ < 2400) {
    step(settings);
    acc_ -= 1.0;
  }
  if (acc_ > 1.0) {
    acc_ = 1.0;
  }
  build_ctrl(settings);
}

void ps3_wave::build_ctrl(const ps3_wave_settings& settings) noexcept {
  const double x0 = static_cast<double>(settings.ffdParam1);
  const double acc = acc_;
  for (std::size_t i = 0; i < kPs3WavePoints; ++i) {
    const std::size_t o = i * 4;
    const double px = prev_[o] + (cur_[o] - prev_[o]) * acc;
    const double py = prev_[o + 1] + (cur_[o + 1] - prev_[o + 1]) * acc;
    const double pz = prev_[o + 2] + (cur_[o + 2] - prev_[o + 2]) * acc;
    const double d = px - x0;
    double s = 0.3;
    if (d >= 0.0) {
      const double qq = std::min(d / 5.0, 1.0);
      s = 1.3 - std::cos(d * kPi / 2.0) * (1.0 - qq * qq * (3.0 - 2.0 * qq));
    }
    pos_[o] = px;
    pos_[o + 1] = py * s;
    pos_[o + 2] = pz * s;
    pos_[o + 3] = 1.0;
  }

  const auto& s1 = settings.ffdScale1;
  const auto& s2 = settings.ffdScale2;
  const auto& off = settings.ffdOffset;
  const int sel = settings.ffdShader;
  if (ffd_sel_ < 0) {
    ffd_cur_ = ffd_prev_ = std::min(sel, 3);
    ffd_sel_ = sel;
  } else if (sel != ffd_sel_) {
    ffd_sel_ = sel;
    ffd_select(sel);
  }
  ffd_samples(ffd_time_, s1, off);
  ffd_time_ = line_time_ * 10.0;

  double ax = static_cast<double>(settings.angle[0]);
  double ay = static_cast<double>(settings.angle[1]);
  double az = static_cast<double>(settings.angle[2]);
  double al = std::sqrt(ax * ax + ay * ay + az * az);
  if (al == 0.0) {
    al = 1.0;
  }
  ax /= al;
  ay /= al;
  az /= al;
  const double t = static_cast<double>(settings.angleRot) * kPi / 180.0;
  const double cs = std::cos(t);
  const double sn = std::sin(t);
  const double ic = 1.0 - cs;
  const double model[16] = {
      ax * ax * ic + cs,       ay * ax * ic + az * sn, az * ax * ic - ay * sn, 0.0,
      ax * ay * ic - az * sn,  ay * ay * ic + cs,       az * ay * ic + ax * sn, 0.0,
      ax * az * ic + ay * sn,  ay * az * ic - ax * sn, az * az * ic + cs,      0.0,
      static_cast<double>(settings.position[0]),
      static_cast<double>(settings.position[1]),
      static_cast<double>(settings.position[2]), 1.0};
  double projection_m[16];
  projection(settings.firmware, projection_m);
  const double view[16] = {1.0, 0.0, 0.0, 0.0, 0.0, 1.0, 0.0, 0.0,
                           0.0, 0.0, 1.0, 0.0, 0.0, 0.0, -2.0, 1.0};
  double view_model[16];
  mul(view, model, view_model);
  double mvp[16];
  mul(projection_m, view_model, mvp);

  double v[3];
  for (std::size_t i = 0; i < kPs3WavePoints; ++i) {
    const std::size_t o = i * 4;
    ffd_point(pos_[o], pos_[o + 1], pos_[o + 2], s1, s2, off, v);
    const double x = v[0];
    const double y = v[1];
    const double z = v[2];
    ctrl_[o] = static_cast<float>(mvp[0] * x + mvp[4] * y + mvp[8] * z +
                                  mvp[12]);
    ctrl_[o + 1] = static_cast<float>(mvp[1] * x + mvp[5] * y + mvp[9] * z +
                                      mvp[13]);
    ctrl_[o + 2] = static_cast<float>(mvp[2] * x + mvp[6] * y + mvp[10] * z +
                                      mvp[14]);
    ctrl_[o + 3] = static_cast<float>(mvp[3] * x + mvp[7] * y + mvp[11] * z +
                                      mvp[15]);
  }
}

}  // namespace openxmb::switch_port
