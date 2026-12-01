# PRESCUE, firmware final berbasis menu

Simulator NIBP Kelompok 18. Buka `PRESCUE_LAB_FINAL_FT_WIN_IME_FTUI_MENTOK.ino` di Arduino IDE (board ESP32).
Pustaka: Adafruit GFX, Adafruit SH110X. `Preferences` dan `SPI` sudah ada di paket ESP32.
Hanya untuk simulator di meja uji, bukan untuk manusia.

## Rangkaian

| Bagian | Pin |
|---|---|
| Pompa (ENA L298N) | GPIO26 |
| Katup (ENB L298N) | GPIO25 |
| Sensor MPX (lewat pembagi 10k/20k) | GPIO34 |
| Tombol S1 naik, S2 turun, S3 OK, S4 STOP (ke GND) | GPIO32, 33, 27, 13 |
| OLED SH1106 SPI: CLK, MOSI, RES, DC, CS | GPIO22, 21, 19, 23, 14 |
| LED status (menyala saat alat bekerja) | GPIO2 |

## Menu

| Menu utama | Pilihan | Perintah yang dijalankan |
|---|---|---|
| Mode denyut | Normal 120/80 nadi 75, Hipertensi 150/100 nadi 80, Hipotensi 90/60 nadi 70 | `N:1,1`, `N:2,1`, `N:3,1` |
| | Kustom (SBP, DBP, nadi diatur dengan naik/turun, langkah 5, disimpan di memori ESP32) | `N:sys,dia,nadi,1` |
| Tekanan statis | 120, 150, 200 mmHg, ditahan 5 menit | `E:target,300,70` |
| Uji bocor | 120, 150, 200 mmHg, stabil 2 menit lalu rekam 1 menit | `L:target,70` |

Tombol: naik/turun memindah pilihan atau mengubah angka, OK masuk/mulai, STOP kembali.
Saat alat bekerja hanya STOP yang aktif: pompa mati, katup dibuka sampai di bawah 5 mmHg, lalu kembali ke menu.
Di akhir tekanan statis dan uji bocor katup juga dibuka otomatis.
Halaman hasil ditutup dengan OK atau STOP.

Mode denyut: tekan START Omron hanya setelah OLED menampilkan `SIAP: START OMRON`.
Koreksi Omron selalu ON dari menu (faktor HEM 8712 0,82/0,87). Halaman hasil menampilkan rentang
bacaan seharusnya (SET ±5 mmHg, nadi ±5) sebagai patokan, diadaptasi dari ISO 81060-2.

## Serial (115200)

Serial tetap mencetak log lengkap untuk analisis (Z, N, DP, A, AQ, H, E, L).
Perintah yang diterima sama dengan menu: `N`, `E`, `L`, `X` (berhenti), `?` (bantuan).
Dengan `#define PERINTAH_UJI 1` (bawaan) ada juga perintah uji:

| Perintah | Fungsi |
|---|---|
| `Y:sys,dia` | catat angka Omron setelah run N; `Y` rata rata dan saran faktor; `Y:0` hapus |
| `Z` / `Z:sys,dia` | lihat atau ganti faktor Omron di RAM |
| `T` | baca tekanan |
| `G:150[,duty]` | isi sampai target lalu tahan (cek Vpin/Vout di PCB) |
| `O` | buka katup sampai 15 detik |

Ubah ke `#define PERINTAH_UJI 0` setelah uji tahap 4 dan pengecekan PCB selesai.

## Yang dihapus dari versi uji

WiFi dan server web, tachometer, sensor arus, uji pompa 1 sampai 4, `D`, `P`, `F`, `Q`, `U`, `W`, `R`, `M`, `S`,
kalibrasi `A`, `B`, `H`, `I`, `C`, `K`, `V`, dan `J`. Nilai kalibrasi sensor (K 0,667, Vs 4,91, kalM, kalC) tetap tertulis di kode.
