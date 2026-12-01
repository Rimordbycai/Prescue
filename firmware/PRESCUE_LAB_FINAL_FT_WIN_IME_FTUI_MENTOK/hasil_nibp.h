#pragma once
// Osilometri EKSPERIMENTAL simulator; bukan hasil Omron atau validasi medis.
// Baseline robust 300 ms sebelum ON; amp tetap MEAN residual 150 ms setelah OFF.
// PascaPeak adalah maksimum residual SESUDAH OFF, bukan puncak saat pompa ON.
// Rasio historis .70/.45 dipertahankan, tidak dikalibrasi ulang.
// Catatan asal: fit 10 rekaman N/HEM 8712 (12 Nov 2026), leave-one-out
// RMS ~4.5 SYS/~3.5 DIA mmHg; BUKAN validasi independen. Fit baseline kini
// berubah: angka historis itu bukan bukti kinerja versi ini.
// V4 menambah: ambilBaru() untuk umpan balik, rasioDi() untuk perintah Y,
// dan kelas UmpanBalik. hitung() tidak diubah.
#include <math.h>
#include <stdint.h>

namespace hasil_nibp {
constexpr int MAKS_DENYUT = 160;
constexpr int UKURAN_CINCIN = 64;
constexpr uint32_t PRA_MS = 300;
constexpr int PRA_MIN_SAMPEL = 18;
constexpr uint32_t PASCA_MS = 150;
constexpr int PASCA_MIN = 8;
constexpr uint32_t JEDA_PUNCAK_MS = 500;
constexpr int JENDELA_RATA = 5;
constexpr float RASIO_SYS = 0.72f;   // V4.3: rasio rancangan amplop (0,70/0,45 tidak pernah tercapai di sisi bawah)
constexpr float RASIO_DIA = 0.83f;
constexpr int MIN_DENYUT = 8;
constexpr float MIN_AMP_MAKS = 0.5f;
// Batas kualitas konservatif engineering, bukan batas klinis/kalibrasi.
constexpr float MAKS_RMS_PRA = 0.6f;
enum Kualitas : uint16_t {
  PRA_KURANG = 1, PRA_BURUK = 2, PASCA_KURANG = 4, PASCA_SPIKE = 8,
  NONFINITE = 16, AMP_NONPOSITIF = 32, TERPOTONG = 64
};
struct Denyut {
  uint32_t ts = 0;
  float p = NAN, amp = NAN, laju = NAN;
  float praRms = NAN, praRmsSemua = NAN, pascaPeak = NAN;
  uint16_t praN = 0, praOutlier = 0, pascaN = 0, flags = 0;
};
struct Hasil {
  bool valid = false;
  bool sysOk = false, diaOk = false, nadiOk = false;
  float sys = 0, dia = 0, map = 0, nadi = 0;
  float kempis = 0, ampMaks = 0;
  int jumlah = 0;
  const char *alasan = "";
};
class Perekam {
 public:
  void mulai() {
    nCincin = 0; kepala = 0; nDenyut = 0; nDiambil = 0; menunggu = false; disiapkan = false;
    nonfinite = false; penuh = false; pMaks = -1e9f; tMaks = 0;
  }
  // Timestamp aktual; tidak mengarang sampel selama pulse blocking atau celah Serial.
  void sampel(uint32_t t, float x) {
    if (!isfinite(x)) nonfinite = true;
    if (isfinite(x) && x > pMaks) { pMaks = x; tMaks = t; }
    if (menunggu) {
      if (t >= teSelesai + PASCA_MS) selesaikan(false);
      else if (t >= teSelesai && (!nPasca || t - pascaT[nPasca - 1] >= 5)) {
        if (nPasca < UKURAN_CINCIN) { pascaX[nPasca] = x; pascaT[nPasca++] = t; }
      }
    }
    cincinT[kepala] = t; cincinX[kepala] = x;
    kepala = (kepala + 1) % UKURAN_CINCIN;
    if (nCincin < UKURAN_CINCIN) ++nCincin;
  }
  void dorongMulai(uint32_t ts) {
    if (menunggu) selesaikan(true);
    calon = Denyut(); calon.ts = ts; disiapkan = true;
    float u[UKURAN_CINCIN], x[UKURAN_CINCIN], v[UKURAN_CINCIN];
    int n = 0; uint32_t terakhir = ts;
    for (int i = 0; i < nCincin; ++i) {
      int k = (kepala - 1 - i + UKURAN_CINCIN) % UKURAN_CINCIN;
      if (cincinT[k] >= ts || ts - cincinT[k] > PRA_MS || terakhir - cincinT[k] < 5) continue;
      terakhir = cincinT[k];
      if (!isfinite(cincinX[k])) { calon.flags |= NONFINITE; continue; }
      u[n] = -(float)(ts - cincinT[k]); x[n++] = cincinX[k];
    }
    calon.praN = n;
    if (n < PRA_MIN_SAMPEL || u[0] - u[n - 1] < 170 || u[0] < -30) { calon.flags |= PRA_KURANG; return; }
    for (int i = 1; i < n; ++i) if (u[i - 1] - u[i] > 40) calon.flags |= PRA_KURANG;
    // Theil-Sen seed tahan impuls, kemudian OLS hanya inlier. Bukan abs/clip amplitudo.
    static float slopes[UKURAN_CINCIN * (UKURAN_CINCIN - 1) / 2];
    int ns = 0;
    for (int i = 0; i < n; ++i) for (int j = i + 1; j < n; ++j)
      if (u[i] - u[j] >= 50) slopes[ns++] = (x[i] - x[j]) / (u[i] - u[j]);
    if (!ns) { calon.flags |= PRA_KURANG; return; }
    float b = median(slopes, ns);
    for (int i = 0; i < n; ++i) v[i] = x[i] - b * u[i];
    float a = median(v, n);
    for (int i = 0; i < n; ++i) v[i] = fabsf(x[i] - a - b * u[i]);
    float batas = fmaxf(0.5f, 3.0f * 1.4826f * median(v, n));
    bool pakai[UKURAN_CINCIN];
    float st = 0, sx = 0, stt = 0, stx = 0; int ni = 0;
    for (int i = 0; i < n; ++i) {
      pakai[i] = fabsf(x[i] - a - b * u[i]) <= batas;
      if (!pakai[i]) continue;
      st += u[i]; sx += x[i]; stt += u[i] * u[i]; stx += u[i] * x[i]; ++ni;
    }
    calon.praOutlier = n - ni;
    float pembagi = ni * stt - st * st;
    if (ni < PRA_MIN_SAMPEL || fabsf(pembagi) < 1e-6f) { calon.flags |= PRA_KURANG; return; }
    calon.laju = (ni * stx - st * sx) / pembagi;
    calon.p = (sx - calon.laju * st) / ni;
    float ss = 0, semua = 0;
    for (int i = 0; i < n; ++i) {
      float r = x[i] - calon.p - calon.laju * u[i];
      semua += r * r; if (pakai[i]) ss += r * r;
    }
    calon.praRms = sqrtf(ss / ni); calon.praRmsSemua = sqrtf(semua / n);
    if (!isfinite(calon.p) || !isfinite(calon.laju) || !isfinite(calon.praRms) ||
        !isfinite(calon.praRmsSemua)) calon.flags |= NONFINITE;
    if (calon.praRms > MAKS_RMS_PRA || calon.praOutlier * 5 > n) calon.flags |= PRA_BURUK;
  }
  // Fit dilakukan sebelum ON; pindahkan intercept ke timestamp nyata tepat sebelum motor.
  void dorongAktif(uint32_t ts) {
    if (!disiapkan) return;
    uint32_t dt = ts - calon.ts;
    if (dt > 30) calon.flags |= PRA_KURANG;
    calon.p += calon.laju * dt;
    calon.ts = ts;
  }
  void dorongSelesai(uint32_t te) {
    if (!disiapkan) return;
    teSelesai = te; nPasca = 0; menunggu = true; disiapkan = false;
  }
  void tutup() { if (menunggu) selesaikan(true); }
  int jumlahTerekam() const { return nDenyut; }
  // V4: denyut yang baru selesai diukur sejak panggilan terakhir (untuk umpan balik).
  bool ambilBaru(Denyut &d) {
    if (nDiambil >= nDenyut) return false;
    d = data[nDiambil++];
    return true;
  }
  const Denyut &denyut(int i) const { return data[i]; }
  uint32_t waktuPuncak() const { return tMaks; }

  bool hitung(Hasil &h, bool selesai = true) const {
    h = Hasil();
    if (!selesai || menunggu || disiapkan) { h.alasan = "rekaman belum selesai"; return false; }
    if (nonfinite || penuh) { h.alasan = "sampel nonfinite atau buffer penuh"; return false; }
    static float p[MAKS_DENYUT], a[MAKS_DENYUT], s[MAKS_DENYUT];
    static uint32_t ts[MAKS_DENYUT];
    int n = 0;
    // V4.3: pemilihan denyut sama dengan rasioDi (V4.2). Dataran puncak Omron, flag 1/4/16/64,
    // dan tekanan yang tidak turun dilewati; flag 2/8/32 tetap dipakai, diredam rata rata 5 denyut.
    const uint16_t tolak = PRA_KURANG | PASCA_KURANG | NONFINITE | TERPOTONG;
    for (int i = 0; i < nDenyut; ++i) {
      const Denyut &d = data[i];
      if (d.ts < tMaks + JEDA_PUNCAK_MS) continue;
      if (!(d.p < pMaks - 5.0f)) continue;
      if ((d.flags & tolak) || !isfinite(d.p) || !isfinite(d.amp)) continue;
      if (n && (d.p >= p[n - 1] || d.ts <= ts[n - 1])) continue;
      p[n] = d.p; a[n] = d.amp; ts[n++] = d.ts;
    }
    h.jumlah = n;
    if (n < MIN_DENYUT) { h.alasan = "denyut fase kempis kurang dari 8"; return false; }
    const int k = JENDELA_RATA / 2;
    // Hanya jendela LENGKAP: rata-rata pendek di tepi tidak boleh menjadi MAP/crossing.
    for (int i = k; i < n - k; ++i) {
      float j = 0; for (int q = i - k; q <= i + k; ++q) j += a[q];
      s[i] = j / JENDELA_RATA;
    }
    int im = k;
    for (int i = k + 1; i < n - k; ++i) if (s[i] > s[im]) im = i;
    h.ampMaks = s[im]; h.map = p[im];
    if (!isfinite(h.ampMaks) || h.ampMaks < MIN_AMP_MAKS) { h.alasan = "amplitudo maksimum tidak layak"; return false; }
    if (im - k < 3 || n - k - 1 - im < 3) { h.alasan = "puncak amplop dekat tepi"; return false; }
    float ambang = RASIO_SYS * h.ampMaks;
    for (int i = im - 1; i >= k; --i) if (s[i] < ambang) {
      float f = (ambang - s[i]) / (s[i + 1] - s[i]);
      h.sys = p[i] + f * (p[i + 1] - p[i]); h.sysOk = isfinite(h.sys); break;
    }
    ambang = RASIO_DIA * h.ampMaks;
    for (int i = im + 1; i < n - k; ++i) if (s[i] < ambang) {
      float f = (ambang - s[i]) / (s[i - 1] - s[i]);
      h.dia = p[i] + f * (p[i - 1] - p[i]); h.diaOk = isfinite(h.dia); break;
    }
    if (!h.sysOk || !h.diaOk) { h.alasan = "crossing SYS/DIA tidak lengkap"; return false; }
    if (!(h.sys > h.map && h.map > h.dia)) { h.alasan = "urutan tekanan tidak layak"; return false; }
    static float selang[MAKS_DENYUT]; int ns = 0, lalu = -1;
    for (int i = 0; i < n; ++i) {
      if (a[i] < 0.25f * h.ampMaks) continue;
      if (lalu >= 0 && ts[i] - ts[lalu] < 1500) selang[ns++] = (float)(ts[i] - ts[lalu]);
      lalu = i;
    }
    if (ns >= 3) { h.nadi = 60000.0f / median(selang, ns); h.nadiOk = isfinite(h.nadi); }
    h.kempis = (p[0] - p[n - 1]) * 1000.0f / (float)(ts[n - 1] - ts[0]);
    if (!isfinite(h.kempis)) { h.alasan = "laju kempis nonfinite"; return false; }
    h.valid = true; return true;
  }
  // V4, perintah Y: rasio amplitudo terukur (rata rata 5 denyut, jendela lengkap) pada
  // tekanan tertentu dibagi puncak amplop. Pemilihan denyut sama ketatnya dengan hitung():
  // satu denyut fase kempis gagal kualitas membuat rasio tidak dihitung.
  bool rasioDi(float tekanan, float &rasio, const char *&alasan) const {
    alasan = "";
    if (menunggu || disiapkan) { alasan = "rekaman belum selesai"; return false; }
    if (nonfinite || penuh) { alasan = "sampel nonfinite atau buffer penuh"; return false; }
    static float p[MAKS_DENYUT], a[MAKS_DENYUT], s[MAKS_DENYUT];
    static uint32_t ts[MAKS_DENYUT];
    int n = 0;
     // V4.2: denyut yang bermasalah dilewati, bukan membuat seluruh run ditolak.
    const uint16_t tolak = PRA_KURANG | PASCA_KURANG | NONFINITE | TERPOTONG;
    for (int i = 0; i < nDenyut; ++i) {
      const Denyut &d = data[i];
      if (d.ts < tMaks + JEDA_PUNCAK_MS) continue;
      if (!(d.p < pMaks - 5.0f)) continue;                 // masih di dataran puncak Omron
      if ((d.flags & tolak) || !isfinite(d.p) || !isfinite(d.amp)) continue;
      if (n && (d.p >= p[n - 1] || d.ts <= ts[n - 1])) continue;
      p[n] = d.p; a[n] = d.amp; ts[n++] = d.ts;
    }
    if (n < MIN_DENYUT) { alasan = "denyut fase kempis kurang dari 8"; return false; }
    const int k = JENDELA_RATA / 2;
    for (int i = k; i < n - k; ++i) {
      float j = 0; for (int q = i - k; q <= i + k; ++q) j += a[q];
      s[i] = j / JENDELA_RATA;
    }
    int im = k;
    for (int i = k + 1; i < n - k; ++i) if (s[i] > s[im]) im = i;
    if (!isfinite(s[im]) || s[im] < MIN_AMP_MAKS) { alasan = "amplitudo maksimum tidak layak"; return false; }
    // p turun seiring indeks: sisi atas k..im, sisi bawah im..n-k-1
    int dari = tekanan >= p[im] ? k : im;
    int sampai = tekanan >= p[im] ? im : n - k - 1;
    for (int i = dari; i < sampai; ++i) {
      if (tekanan <= p[i] && tekanan >= p[i + 1]) {
        float f = (p[i] - p[i + 1]) > 1e-6f ? (p[i] - tekanan) / (p[i] - p[i + 1]) : 0;
        rasio = (s[i] + f * (s[i + 1] - s[i])) / s[im];
        return isfinite(rasio);
      }
    }
    alasan = "di luar rentang denyut terukur (jendela lengkap)"; return false;
  }
 private:
  void selesaikan(bool terpotong) {
    menunggu = false;
    if (terpotong) calon.flags |= TERPOTONG;
    calon.pascaN = nPasca;
    if (nPasca < PASCA_MIN || pascaT[nPasca - 1] - pascaT[0] < 100 ||
        pascaT[0] - teSelesai > 30 || teSelesai + PASCA_MS - pascaT[nPasca - 1] > 30)
      calon.flags |= PASCA_KURANG;
    float r[UKURAN_CINCIN], v[UKURAN_CINCIN], jumlah = 0, peak = -INFINITY;
    for (int i = 0; i < nPasca; ++i) {
      if (i && pascaT[i] - pascaT[i - 1] > 30) calon.flags |= PASCA_KURANG;
      r[i] = pascaX[i] - (calon.p + calon.laju * (float)(pascaT[i] - calon.ts));
      if (!isfinite(r[i])) calon.flags |= NONFINITE;
      jumlah += r[i]; if (r[i] > peak) peak = r[i]; v[i] = r[i];
    }
    if (nPasca && !(calon.flags & NONFINITE)) {
      calon.amp = jumlah / nPasca; calon.pascaPeak = peak;
      // V4.1: lonjakan = simpangan dari median 3 sampel tetangga (denyut yang meluruh mulus bukan
      // lonjakan), dengan ambang yang mengikuti derau garis dasar denyut itu sendiri (5 x praRmsSemua).
      // Versi lama memakai median seluruh jendela dan ambang efektif 1 mmHg, sehingga derau biasa
      // sekitar 0,4 sampai 0,8 mmHg sudah memberi flag 8 (13 dari 23 denyut log 23 November).
      float d[UKURAN_CINCIN];
      for (int i = 0; i < nPasca; ++i) {
        int a = i == 0 ? 0 : (i == nPasca - 1 ? nPasca - 3 : i - 1);
        if (a < 0) a = 0;
        float w[3]; int m = 0;
        for (int q = a; q < a + 3 && q < nPasca; ++q) w[m++] = r[q];
        float med = m == 3 ? median(w, 3) : r[i];
        d[i] = fabsf(r[i] - med); v[i] = d[i];
      }
      float batas = fmaxf(1.0f, 4.0f * 1.4826f * median(v, nPasca));
      if (isfinite(calon.praRmsSemua)) batas = fmaxf(batas, 5.0f * calon.praRmsSemua);
      for (int i = 0; i < nPasca; ++i) if (d[i] > batas) calon.flags |= PASCA_SPIKE;
      if (calon.amp <= 0) calon.flags |= AMP_NONPOSITIF;
    }
    if (nDenyut < MAKS_DENYUT) data[nDenyut++] = calon; else penuh = true;
  }
  static float median(float *v, int n) {
    for (int i = 1; i < n; ++i) {
      float x = v[i]; int j = i - 1;
      while (j >= 0 && v[j] > x) { v[j + 1] = v[j]; --j; }
      v[j + 1] = x;
    }
    return (n % 2) ? v[n / 2] : 0.5f * (v[n / 2 - 1] + v[n / 2]);
  }
  uint32_t cincinT[UKURAN_CINCIN], pascaT[UKURAN_CINCIN];
  float cincinX[UKURAN_CINCIN], pascaX[UKURAN_CINCIN];
  int nCincin = 0, kepala = 0, nDenyut = 0, nPasca = 0, nDiambil = 0;
  Denyut data[MAKS_DENYUT], calon;
  bool menunggu = false, disiapkan = false, nonfinite = false, penuh = false;
  uint32_t teSelesai = 0, tMaks = 0;
  float pMaks = -1e9f;
};

// V4: umpan balik amplitudo mode N.
// Per pita tekanan 10 mmHg, k menyatakan ms efektif per mmHg amplitudo A
// (mean residual 150 ms pasca OFF). Waktu mati pompa tidak termasuk k.
// Nilai bertahan antar run sampai ESP32 restart; batas dorongan 20 sampai 120 ms.
// 1 = V4.4 (waktu mati pompa), 0 = cara V4.3, untuk uji banding.
#ifndef PAKAI_WAKTU_MATI
#define PAKAI_WAKTU_MATI 1
#endif
class UmpanBalik {
 public:
  static constexpr int   PITA_MIN = 20, PITA_LEBAR = 10, JUMLAH_PITA = 18;   // 20 sampai 200 mmHg
  static constexpr int   MS_MIN = 20, MS_MAKS = 120;   // V4.2: 80 -> 120 ms
  static constexpr float LAJU = 0.5f;
  static constexpr float K_AWAL = 20.0f; // ms efektif per mmHg A

  static float mati(float p) {
    float d = 10.0f + (p > 100.0f ? 1.5f * (p - 100.0f) : 0.0f);
    return d > 30.0f ? 30.0f : d;
  }

  void hapus() { for (int i = 0; i < JUMLAH_PITA; i++) nilai_[i] = 0; }

  // Pita baru: V4.4 memakai K_AWAL; V4.3 memakai tebakanAwal.
  int ms(float target, float p, int tebakanAwal) const {
    int b = pita(p);
#if PAKAI_WAKTU_MATI
    float m = isfinite(target) && target > 0 ? mati(p) + target * (nilai_[b] > 0 ? nilai_[b] : K_AWAL) : (float)tebakanAwal;
#else
    float m = (nilai_[b] > 0 && isfinite(target)) ? target * nilai_[b] : (float)tebakanAwal;
#endif
    if (!(m >= MS_MIN)) m = MS_MIN;
    if (m > MS_MAKS) m = MS_MAKS;
    return (int)(m + 0.5f);
  }

  // ukur: amplitudo terukur denyut itu. Mengembalikan false bila data tidak dipakai.
  bool belajar(float p, int msDipakai, float target, float ukur) {
    if (!isfinite(p) || !isfinite(ukur) || !isfinite(target) || !(target > 0) || msDipakai <= 0) return false;
    if (ukur < -0.5f) return false;                         // sangat negatif: kemungkinan Omron mulai membuang
    int b = pita(p);
#if PAKAI_WAKTU_MATI
    const float efektif = (float)msDipakai - mati(p);
    if (efektif < 8.0f) return false;                       // terlalu pendek untuk menilai k
    float lama = nilai_[b] > 0 ? nilai_[b] : K_AWAL;
    float baru = ukur > 0.3f ? efektif / ukur : lama * 1.25f;
    if (baru > lama * 1.5f) baru = lama * 1.5f;
    if (baru < lama / 1.5f) baru = lama / 1.5f;
    if (baru < 5) baru = 5;
    if (baru > 80) baru = 80;
#else
    float lama = nilai_[b] > 0 ? nilai_[b] : (float)msDipakai / target;
    float baru = ukur > 0.2f ? (float)msDipakai / ukur : lama * 1.5f;
    if (baru < 5) baru = 5;
    if (baru > 200) baru = 200;
#endif
    nilai_[b] = lama + LAJU * (baru - lama);
    return true;
  }

  float nilai(int b) const { return nilai_[b]; }
  static int pitaBawah(int b) { return PITA_MIN + b * PITA_LEBAR; }

 private:
  static int pita(float p) {
    if (!isfinite(p)) return 0;
    int b = (int)((p - PITA_MIN) / PITA_LEBAR);
    return b < 0 ? 0 : (b >= JUMLAH_PITA ? JUMLAH_PITA - 1 : b);
  }
  float nilai_[JUMLAH_PITA] = {0};
};
} // namespace hasil_nibp
