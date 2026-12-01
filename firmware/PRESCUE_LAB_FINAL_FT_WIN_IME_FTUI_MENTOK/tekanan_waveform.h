#pragma once
// HANYA tekanan pemilih waveform/durasi, bukan sensor mentah atau jalur safety.
#include <math.h>
#include <stdint.h>

namespace tekanan_waveform {
class Estimator {
 public:
  void reset() { n = 0; }
  void sampel(uint32_t t, float p) {
    if (!isfinite(p)) { reset(); return; }
    if (n && t - waktu[n - 1] > 30) reset(); // jangan menjembatani celah pompa/Serial
    if (n && t - waktu[n - 1] < 5) return;   // catch-up loop bukan sampel 100 Hz baru
    if (n == 5) {
      for (int i = 1; i < 5; ++i) { nilai[i - 1] = nilai[i]; waktu[i - 1] = waktu[i]; }
      --n;
    }
    nilai[n] = p; waktu[n++] = t;
  }
  bool baca(uint32_t t, float &p) const {
    if (n != 5 || t - waktu[4] > 20 || waktu[4] - waktu[0] > 60 || waktu[4] - waktu[0] < 20) return false;
    float v[5];
    for (int i = 0; i < 5; ++i) v[i] = nilai[i];
    for (int i = 1; i < 5; ++i) {
      float x = v[i]; int j = i - 1;
      while (j >= 0 && v[j] > x) { v[j + 1] = v[j]; --j; }
      v[j + 1] = x;
    }
    // Minimal tiga titik mendukung median dalam 2 mmHg; bukan detektor semua artefak.
    int dukungan = 0;
    for (int i = 0; i < 5; ++i) if (fabsf(v[i] - v[2]) <= 2.0f) ++dukungan;
    if (dukungan < 3) return false;
    p = v[2]; // tertunda sekitar 20 ms pada 100 Hz; tanpa ekstrapolasi
    return true;
  }
 private:
  float nilai[5];
  uint32_t waktu[5];
  int n = 0;
};
} // namespace tekanan_waveform
