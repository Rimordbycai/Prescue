// PRESCUE: NIBP simulator portabel, Kelompok 18.
// Firmware final berbasis menu tombol. Perintah yang tersisa hanya yang dipakai menu:
//   N (mode denyut), E (tekanan statis), L (uji bocor), ditambah X (berhenti) dan ? (bantuan).
// Logika pembangkit denyut, umpan balik, kalibrasi sensor, dan faktor Omron sama dengan
// kode yang sudah diuji tanggal 27 November (faktor 0,82/0,87).
#include <math.h>
#include <stdlib.h>
#include <ctype.h>
#include <SPI.h>
#include <Adafruit_GFX.h>
#include <Adafruit_SH110X.h>
#include <Preferences.h>
#include "serial_input.h"
#include "physical_menu.h"
#include "hasil_nibp.h"
#include "tekanan_waveform.h"

// ---- Pilihan build ----
// 1: serial juga menerima perintah uji Y, Z, T, G, O (pencatatan Omron, faktor, cek PCB).
// 0: hanya perintah menu. Ubah ke 0 setelah uji tahap 4 dan pengecekan PCB selesai.
#ifndef PERINTAH_UJI
#define PERINTAH_UJI      1
#endif

// ---- Pin ----
#define PIN_MOTOR         26       // ke ENA L298N
#define PIN_KATUP         25       // ke ENB L298N
#define PIN_SENSOR        34       // titik tengah pembagi tegangan sensor
#define PIN_LED           2        // menyala saat alat bekerja
static constexpr uint8_t panelPins[]={32,33,27,13}; // S1 naik, S2 turun, S3 OK, S4 STOP; aktif LOW
#define OLED_CLK          22
#define OLED_MOSI         21
#define OLED_RES          19
#define OLED_DC           23
#define OLED_CS           14

// ---- Batas dan aktuator ----
#define BATAS_GOYANG      25.0f    // simpangan baku maksimum, satuan hitungan ADC
#define BATAS_KERAS       300.0f   // mmHg, di atas ini pompa mati dan katup dibuka otomatis
#define PWM_RES           8
#define PWM_FREK_MOTOR    1000
#define PWM_FREK_KATUP    20000
#define KANAL_MOTOR       0        // timer 0
#define KANAL_KATUP       2        // timer 1, supaya frekuensinya tidak bertabrakan
#define DUTY_KATUP_MAKS   88
#define WAKTU_STABILISASI_L_MS 2000UL
#define BATAS_BUANG_L_MS       15000UL
#define BUANG_AMAN_MMHG        5.0f     // STOP: katup dibuka sampai di bawah 5 mmHg
#define BUANG_AMAN_MAKS_MS     15000UL
#define DURASI_BUKA_MANUAL_MS  15000UL
#define JEDA_KATUP_MANUAL_MS   1000UL

// ---- Amplop mode N ----
// Rasio = besar denyut di titik SYS atau DIA dibagi denyut terbesar (di MAP).
// Koreksi ON: SYS dan DIA amplop dikali FAKTOR_OMRON supaya layar Omron HEM 8712 mendekati SET.
// Faktor final dari uji 27 November (9 run, selisih rata rata SYS +1 sampai +4, DIA -0,7 sampai +2,3).
#define RASIO_UMUM_SYS    0.72f
#define RASIO_UMUM_DIA    0.83f
#define FAKTOR_OMRON_SYS  0.82f
#define FAKTOR_OMRON_DIA  0.87f
#define FAKTOR_MIN        0.60f
#define FAKTOR_MAKS       1.40f
#define FRAKSI_MAP        0.3333f  // MAP = DIA + FRAKSI x (SYS - DIA)
#define TOLERANSI_LAYAR   5        // rentang bacaan seharusnya di layar hasil, mmHg (adaptasi ISO 81060-2)
#define TOLERANSI_NADI    5        // per menit
#define BATAS_BOCOR       5.0f     // mmHg per menit

uint8_t DUTY_KATUP = 84;           // sekitar 6 V rata rata
uint8_t dutyIsi = 70;
bool dibatalkan = false;           // STOP, X, atau darurat
bool darurat = false;              // tekanan melewati BATAS_KERAS
uint8_t kodeGagal = 0;             // alasan E/L gagal, lihat ALASAN_GAGAL
uint32_t katupManualBolehDibuka = 0;

/* ---- kalibrasi sensor MPX (hasil ukur, jangan diubah tanpa kalibrasi ulang) ---- */
float Vs   = 4.91f;                // tegangan catu sensor
float K    = 0.667f;               // rasio pembagi 10k/20k
float kalM = 0.000733038f;         // ADC ke volt GPIO34
float kalC = 0.122760318f;
float KAL_A = 0;
float KAL_B = 0;

/* ================= STATUS UNTUK OLED ================= */
struct PrescueLive {
  panel::Menu menu;
  float pressure=0, raw=0;
  uint32_t updatedAt=0;
  bool sensorValid=false;
  bool pumpOn=false, valveOpen=false, busy=false, membuang=false;
  char command='-';
  // Mode N
  int16_t setSys=120, setDia=80, hr=75;
  uint8_t nVent=0;                 // 0 tidak, 1 buang awal, 2 buang akhir, 3 buang awal timeout
  bool modeClock=false;
  uint32_t modeStarted=0, pulseCount=0;
  // Mode E dan L
  float modeTarget=0;
  uint8_t ePhase=0;                // 1 isi, 2 tahan, 3 tambah
  uint32_t holdStarted=0, refillCount=0;
  uint8_t lPhase=0;                // 1 isi, 2 stabil, 3 rekam
  // Halaman hasil: 0 tidak ada, 'N', 'E', 'L', 'G' gagal, 'D' darurat
  char hJenis=0;
  uint8_t hKode=0;
  bool hSelesai=false, hLolos=false;
  int16_t hSys=0, hDia=0, hHr=0;
  float hTarget=0, hRata=0, hBocor=0;
  uint32_t hTambah=0, hDetik=0;
};
static PrescueLive prescueLive;
static portMUX_TYPE prescueMux = portMUX_INITIALIZER_UNLOCKED;
// Tombol hanya diterima pada halaman yang sudah tergambar di OLED.
static bool shownIdle=false, shownHasil=false;
static uint16_t shownVersi=0;
static uint32_t shownAt=0;

static panel::Buttons buttons;
static bool requireRelease=true;
static SerialLineInput serialInput;
static Preferences setelan;

// Catatan: Arduino membuat prototipe fungsi tepat sebelum definisi fungsi pertama, jadi semua
// struct di atas harus sudah didefinisikan sebelum fungsi pertama ini.
void hitungKoefisien() {
  KAL_A = 7.50062f * kalM / (0.018f * K * Vs);
  KAL_B = 7.50062f * (kalC / (K * Vs) - 0.04f) / 0.018f;
}

static uint8_t samplePanel(){
  uint8_t mask=0;
  for(unsigned i=0;i<4;i++) if(digitalRead(panelPins[i])==LOW) mask|=1u<<i;
  uint8_t edge=buttons.sample(mask,millis());
  if(requireRelease){ if(!mask && !buttons.stable) requireRelease=false; return edge & panel::Stop; }
  return edge;
}
static bool panelStop(){ samplePanel(); return buttons.stable & panel::Stop; }

void prescuePump(bool on){
  portENTER_CRITICAL(&prescueMux); prescueLive.pumpOn=on; portEXIT_CRITICAL(&prescueMux);
}
void prescueValve(bool on){
  portENTER_CRITICAL(&prescueMux); prescueLive.valveOpen=on; portEXIT_CRITICAL(&prescueMux);
}
void prescueNVent(uint8_t phase){
  portENTER_CRITICAL(&prescueMux); prescueLive.nVent=phase; portEXIT_CRITICAL(&prescueMux);
}
void prescueMembuang(bool on){
  portENTER_CRITICAL(&prescueMux); prescueLive.membuang=on; portEXIT_CRITICAL(&prescueMux);
}
void prescueBusy(bool busy, char command){
  portENTER_CRITICAL(&prescueMux);
  prescueLive.busy=busy;
  if(busy){
    prescueLive.command=command;
    prescueLive.nVent=0; prescueLive.modeClock=false; prescueLive.pulseCount=0;
    prescueLive.ePhase=0; prescueLive.lPhase=0; prescueLive.holdStarted=0; prescueLive.refillCount=0;
  }
  portEXIT_CRITICAL(&prescueMux);
  digitalWrite(PIN_LED, busy ? HIGH : LOW);
}
struct PrescueBusyGuard {
  explicit PrescueBusyGuard(char command){prescueBusy(true,command);}
  ~PrescueBusyGuard(){
    // Mode blocking membaca Serial sendiri; buang sisa input dan tunggu tombol dilepas.
    while(Serial.available()) Serial.read();
    serialInput.reset();
    requireRelease=true;
    prescueBusy(false,'-');
  }
};

// Mencatat bacaan untuk OLED, paling sering sekali tiap 600 ms. Di bawah mentah 80
// (sekitar 6 mmHg) sensor berada di dasar jangkauan ADC sehingga ditandai tidak valid.
void prescueNoteRaw(float raw, float sd){
  static uint32_t last=0;
  uint32_t now=millis();
  if((uint32_t)(now-last)<600UL) return;
  last=now;
  float pressure=KAL_A*raw+KAL_B;
  bool valid=isfinite(raw) && isfinite(pressure) &&
             raw>=80.0f && raw<=4050.0f &&
             pressure>=-10.0f && pressure<=300.0f &&
             (sd<0 || (isfinite(sd) && sd<BATAS_GOYANG));
  portENTER_CRITICAL(&prescueMux);
  prescueLive.raw=raw;
  prescueLive.pressure=pressure;
  prescueLive.sensorValid=valid;
  prescueLive.updatedAt=now;
  portEXIT_CRITICAL(&prescueMux);
}

/* ================= OLED ================= */
// Lima baris, jarak 13 piksel, huruf 6x8 (21 kolom). Angka desimal memakai koma.
static const char *const ALASAN_GAGAL[][2]={
  {"",""},
  {"Target tidak","tercapai dalam 90 s"},
  {"Manset lepas atau","bocor besar"},
  {"Tekanan naik","terlalu lambat"},
  {"Tekanan awal tinggi","buang dulu"},
  {"Tekanan tidak turun","ke target"},
  {"30 s menambah tanpa","mencapai target"},
};
static const uint8_t JUMLAH_ALASAN = sizeof(ALASAN_GAGAL)/sizeof(ALASAN_GAGAL[0]);

static void koma(char *s){ for(;*s;++s) if(*s=='.') *s=','; }
static void mmss(char *out,size_t n,uint32_t detik){
  snprintf(out,n,"%02lu:%02lu",(unsigned long)(detik/60UL),(unsigned long)(detik%60UL));
}
// "Manset  134,2 mmHg". Di bawah jangkauan ADC ditulis "<6".
static void teksTekanan(char *out,size_t n,const char *label,const PrescueLive &t,uint32_t now){
  char v[12];
  if(!t.updatedAt || (uint32_t)(now-t.updatedAt)>=2000UL || !isfinite(t.pressure)) strcpy(v,"--");
  else if(t.raw<80.0f) strcpy(v,"<6");
  else if(!t.sensorValid) strcpy(v,"--");
  else { snprintf(v,sizeof(v),"%.1f",t.pressure); koma(v); }
  snprintf(out,n,"%-7s%6s mmHg",label,v);
}

static void gambarLayar(Adafruit_SH1106G &display, const PrescueLive &t, uint32_t now){
  char L[5][32]={{0}};
  char w[16];
  const panel::Menu &m=t.menu;
  if(t.busy && t.membuang){
    strcpy(L[0],"MEMBUANG");
    teksTekanan(L[1],sizeof(L[1]),"Manset",t,now);
    strcpy(L[2],"Katup terbuka");
    strcpy(L[3],"Sampai di bawah 5");
  } else if(t.busy && t.command=='N'){
    snprintf(L[0],sizeof(L[0]),"DENYUT %d/%d  N%d",t.setSys,t.setDia,t.hr);
    teksTekanan(L[1],sizeof(L[1]),"Manset",t,now);
    snprintf(L[2],sizeof(L[2]),"Denyut ke %lu",(unsigned long)t.pulseCount);
    if(t.nVent==1) strcpy(L[3],"TUNGGU, JANGAN START");
    else if(t.nVent==2) strcpy(L[3],"Membuang sisa udara");
    else if(t.nVent==3 && t.pulseCount==0) strcpy(L[3],"PERIKSA SISA TEKANAN");
    else if(t.modeClock && t.pulseCount==0) strcpy(L[3],"SIAP: START OMRON");
    else if(t.modeClock){ mmss(w,sizeof(w),(now-t.modeStarted)/1000UL); snprintf(L[3],sizeof(L[3]),"Waktu      %s",w); }
    strcpy(L[4],"STOP: berhenti");
  } else if(t.busy && t.command=='E'){
    snprintf(L[0],sizeof(L[0]),"STATIS   %.0f mmHg",t.modeTarget);
    teksTekanan(L[1],sizeof(L[1]),"Aktual",t,now);
    if(t.ePhase>=2){ mmss(w,sizeof(w),(now-t.holdStarted)/1000UL); snprintf(L[2],sizeof(L[2]),"Waktu      %s",w); }
    else strcpy(L[2],"Waktu    mengisi");
    snprintf(L[3],sizeof(L[3]),"Tambah     %lu kali",(unsigned long)t.refillCount);
    strcpy(L[4],"STOP: buang");
  } else if(t.busy && t.command=='L'){
    snprintf(L[0],sizeof(L[0]),"BOCOR    %.0f mmHg",t.modeTarget);
    teksTekanan(L[1],sizeof(L[1]),"Aktual",t,now);
    const uint32_t lalu=(now-t.modeStarted)/1000UL;
    if(t.lPhase==2){
      strcpy(L[2],"Tahap     stabil");
      mmss(w,sizeof(w),lalu<180UL ? 180UL-lalu : 0); snprintf(L[3],sizeof(L[3]),"Sisa       %s",w);
    } else if(t.lPhase==3){
      strcpy(L[2],"Tahap     rekam");
      mmss(w,sizeof(w),lalu<60UL ? 60UL-lalu : 0); snprintf(L[3],sizeof(L[3]),"Sisa       %s",w);
    } else strcpy(L[2],"Tahap     mengisi");
    strcpy(L[4],"STOP: buang");
  } else if(t.busy){
    snprintf(L[0],sizeof(L[0]),"PERINTAH UJI %c",t.command);
    teksTekanan(L[1],sizeof(L[1]),"Manset",t,now);
    snprintf(L[2],sizeof(L[2]),"Pompa %s",t.pumpOn ? "ON" : "OFF");
    snprintf(L[3],sizeof(L[3]),"Katup %s",t.valveOpen ? "BUKA" : "TUTUP");
    strcpy(L[4],"STOP: berhenti");
  } else if(t.hJenis=='N'){
    if(t.hSelesai) snprintf(L[0],sizeof(L[0]),"SELESAI %d/%d N%d",t.hSys,t.hDia,t.hHr);
    else strcpy(L[0],"WAKTU HABIS 120 s");
    strcpy(L[1],"Bacaan seharusnya:");
    snprintf(L[2],sizeof(L[2]),"SYS  %3d s/d %d",t.hSys-TOLERANSI_LAYAR,t.hSys+TOLERANSI_LAYAR);
    snprintf(L[3],sizeof(L[3]),"DIA  %3d s/d %d",t.hDia-TOLERANSI_LAYAR,t.hDia+TOLERANSI_LAYAR);
    snprintf(L[4],sizeof(L[4]),"Nadi %3d s/d %d",t.hHr-TOLERANSI_NADI,t.hHr+TOLERANSI_NADI);
  } else if(t.hJenis=='E'){
    strcpy(L[0],"STATIS SELESAI");
    snprintf(L[1],sizeof(L[1]),"Target    %.0f mmHg",t.hTarget);
    snprintf(w,sizeof(w),"%.1f",t.hRata); koma(w);
    snprintf(L[2],sizeof(L[2]),"Rata %7s mmHg",w);
    snprintf(L[3],sizeof(L[3]),"Tambah     %lu kali",(unsigned long)t.hTambah);
    mmss(w,sizeof(w),t.hDetik); snprintf(L[4],sizeof(L[4]),"Waktu      %s",w);
  } else if(t.hJenis=='L'){
    strcpy(L[0],"UJI BOCOR SELESAI");
    snprintf(L[1],sizeof(L[1]),"Target    %.0f mmHg",t.hTarget);
    snprintf(w,sizeof(w),"%.1f",t.hBocor); koma(w);
    snprintf(L[2],sizeof(L[2]),"Bocor %s mmHg/mnt",w);
    strcpy(L[3],"Batas 5 mmHg/mnt");
    strcpy(L[4],t.hLolos ? "LULUS" : "TIDAK LULUS");
  } else if(t.hJenis=='G'){
    const uint8_t k=t.hKode<JUMLAH_ALASAN ? t.hKode : 0;
    strcpy(L[0],"GAGAL");
    strcpy(L[1],ALASAN_GAGAL[k][0]);
    strcpy(L[2],ALASAN_GAGAL[k][1]);
    strcpy(L[3],"Cek selang/manset");
  } else if(t.hJenis=='D'){
    strcpy(L[0],"BERHENTI DARURAT");
    strcpy(L[1],"Tekanan > 300 mmHg");
    strcpy(L[2],"Pompa mati,");
    strcpy(L[3],"katup dibuka");
    strcpy(L[4],"Periksa alat");
  } else if(m.page==panel::Utama){
    static const char *const item[3]={"Mode denyut","Tekanan statis","Uji bocor"};
    strcpy(L[0],"NIBP SIM");
    for(uint8_t i=0;i<3;i++) snprintf(L[1+i],sizeof(L[1+i]),"%s %s",m.cursor==i ? ">" : " ",item[i]);
    teksTekanan(L[4],sizeof(L[4]),"Manset",t,now);
  } else if(m.page==panel::PilihDenyut){
    strcpy(L[0],"MODE DENYUT");
    for(uint8_t i=0;i<4;i++){
      const panel::Preset &p = i<3 ? panel::PRESET_TETAP[i] : m.kustom;
      snprintf(w,sizeof(w),"%d/%d",p.sys,p.dia);
      snprintf(L[1+i],sizeof(L[1+i]),"%s %-10s %7s",m.cursor==i ? ">" : " ",panel::NAMA_PRESET[i],w);
    }
  } else if(m.page==panel::Kustom){
    strcpy(L[0],"KUSTOM");
    snprintf(L[1],sizeof(L[1]),"%s SBP   %3d mmHg",m.field==0 ? ">" : " ",m.kustom.sys);
    snprintf(L[2],sizeof(L[2]),"%s DBP   %3d mmHg",m.field==1 ? ">" : " ",m.kustom.dia);
    snprintf(L[3],sizeof(L[3]),"%s Nadi  %3d /mnt",m.field==2 ? ">" : " ",m.kustom.hr);
    snprintf(L[4],sizeof(L[4]),"%s MULAI",m.field==3 ? ">" : " ");
  } else {
    const bool statis=m.page==panel::Statis;
    strcpy(L[0],statis ? "TEKANAN STATIS" : "UJI BOCOR");
    for(uint8_t i=0;i<3;i++)
      snprintf(L[1+i],sizeof(L[1+i]),"%s %d mmHg",m.cursor==i ? ">" : " ",panel::TARGET_PILIHAN[i]);
    strcpy(L[4],statis ? "Tahan 5 menit" : "Total sekitar 3 menit");
  }
  display.clearDisplay();
  for(uint8_t r=0;r<5;r++){
    display.setCursor(0,r*13);
    for(uint8_t i=0;i<21 && L[r][i];++i) display.write(L[r][i]);
  }
  display.display();
}

void prescueOledTask(void*){
  SPI.begin(OLED_CLK, -1, OLED_MOSI, -1);
  Adafruit_SH1106G display(128, 64, &SPI, OLED_DC, OLED_RES, OLED_CS, 1000000UL);
  // Inisialisasi SH1106 melalui SPI dengan reset layar aktif.
  if(!display.begin(0, true)){
    Serial.println("# OLED OFF: inisialisasi gagal; alat tetap bisa dipakai lewat serial.");
    vTaskDelete(nullptr);
    return;
  }
  display.setTextSize(1);
  display.setTextColor(SH110X_WHITE);
  display.setTextWrap(false);
  for(;;){
    PrescueLive t;
    portENTER_CRITICAL(&prescueMux); t=prescueLive; portEXIT_CRITICAL(&prescueMux);
    gambarLayar(display,t,millis());
    portENTER_CRITICAL(&prescueMux);
    shownIdle=!t.busy; shownHasil=t.hJenis!=0; shownVersi=t.menu.versi; shownAt=millis();
    portEXIT_CRITICAL(&prescueMux);
    vTaskDelay(pdMS_TO_TICKS(t.busy ? 400 : 100));
  }
}

/* ================= PWM, POMPA, DAN KATUP ================= */
void pwmSetup() {
#if defined(ESP_ARDUINO_VERSION_MAJOR) && ESP_ARDUINO_VERSION_MAJOR >= 3
  ledcAttachChannel(PIN_MOTOR, PWM_FREK_MOTOR, PWM_RES, KANAL_MOTOR);
  ledcAttachChannel(PIN_KATUP, PWM_FREK_KATUP, PWM_RES, KANAL_KATUP);
#else
  ledcSetup(KANAL_MOTOR, PWM_FREK_MOTOR, PWM_RES);
  ledcAttachPin(PIN_MOTOR, KANAL_MOTOR);
  ledcSetup(KANAL_KATUP, PWM_FREK_KATUP, PWM_RES);
  ledcAttachPin(PIN_KATUP, KANAL_KATUP);
#endif
}

void tulisPwm(uint8_t pin, uint8_t kanal, uint8_t persen) {
  if (persen > 100) persen = 100;
  uint32_t n = (uint32_t)persen * 255 / 100;
#if defined(ESP_ARDUINO_VERSION_MAJOR) && ESP_ARDUINO_VERSION_MAJOR >= 3
  (void)kanal;
  ledcWrite(pin, n);
#else
  (void)pin;
  ledcWrite(kanal, n);
#endif
}

void motor(uint8_t persen) { tulisPwm(PIN_MOTOR, KANAL_MOTOR, persen); prescuePump(persen > 0); }
void motorMati()           { motor(0); }
void katupBuka() {
  uint8_t d = DUTY_KATUP;
  if (d > DUTY_KATUP_MAKS) d = DUTY_KATUP_MAKS;
  tulisPwm(PIN_KATUP, KANAL_KATUP, d);
  prescueValve(true);
}
void katupTutup() { tulisPwm(PIN_KATUP, KANAL_KATUP, 0); prescueValve(false); }
void semuaMati()  { motorMati(); katupTutup(); }

/* ================= SENSOR MPX ================= */
float bacaCepat() {
  uint32_t j = 0;
  for (uint8_t i = 0; i < 8; i++) { j += analogRead(PIN_SENSOR); delayMicroseconds(150); }
  float raw = (float)j / 8.0f;
  prescueNoteRaw(raw, -1.0f);
  return raw;
}

void bacaStat(float &rata, float &simpangan) {
  const uint16_t N = 64;
  float m = 0, s = 0;
  for (uint16_t i = 1; i <= N; i++) {
    float v = analogRead(PIN_SENSOR);
    float d = v - m;
    m += d / i;
    s += d * (v - m);
    delayMicroseconds(150);
  }
  rata = m;
  simpangan = sqrtf(s / (N - 1));
  prescueNoteRaw(rata, simpangan);
}

float keMmHg(float mentah) { return KAL_A * mentah + KAL_B; }

float bacaMilivolt() {
  uint32_t j = 0;
  for (uint8_t i = 0; i < 32; i++) { j += analogReadMilliVolts(PIN_SENSOR); delayMicroseconds(150); }
  return (float)j / 32.0f;
}

// Bacaan cadangan dengan kalibrasi pabrik ESP32, khusus pengaman tekanan lebih.
float mmHgMudah() {
  float vPin = bacaMilivolt() / 1000.0f;
  float vOut = vPin / K;
  return 7.50062f * (vOut / Vs - 0.04f) / 0.018f;
}

void prescueIdleSample(){
  static uint32_t last=0;
  uint32_t now=millis();
  if((uint32_t)(now-last)<800UL) return;
  last=now;
  float r,sd;
  bacaStat(r,sd);
}

/* ================= PENGAMAN ================= */
// Tekanan lebih dari BATAS_KERAS: pompa mati, katup dibuka sampai di bawah 20 mmHg.
bool lewatBatas() {
  float p = mmHgMudah();
  if (p > BATAS_KERAS) {
    motorMati();
    Serial.printf("# HENTI DARURAT M=%.1f. Buang sampai M<20, maksimum 15 detik.\n", p);
    katupBuka();
    uint32_t mulai = millis();
    while (p >= 20 && millis() - mulai < 15000UL) {
      while (Serial.available()) Serial.read();
      delay(5);
      p = mmHgMudah();
    }
    katupTutup();
    if (p >= 20) Serial.printf("# PERINGATAN: pelepasan darurat TIMEOUT, sisa M=%.1f mmHg!\n", p);
    else Serial.printf("# Pelepasan darurat selesai, M=%.1f mmHg.\n", p);
    dibatalkan = true;
    darurat = true;
    return true;
  }
  return false;
}

// Tombol STOP atau x di serial.
bool cekBatal() {
  if (dibatalkan) return true;
  bool batal = panelStop();
  while (Serial.available()) {
    if (tolower(Serial.read()) == 'x') batal = true;
  }
  if (batal) {
    semuaMati();
    dibatalkan = true;
    Serial.println("# DIHENTIKAN");
    return true;
  }
  return false;
}

void akhirOtomatis() {
  semuaMati();
  Serial.println("# Pompa mati, katup tertutup.");
}

// Sesuai spesifikasi tombol STOP, dan juga di akhir E/L: katup dibuka sampai tekanan di bawah
// 5 mmHg (minimal 2 s, paling lama 15 s), lalu ditutup.
void buangSampaiAman() {
  motorMati();
  prescueMembuang(true);
  katupBuka();
  const uint32_t mulai = millis();
  uint32_t diBawah = 0;
  float p = keMmHg(bacaCepat());
  while (millis() - mulai < BUANG_AMAN_MAKS_MS) {
    delay(50);
    samplePanel();                 // status tombol tetap terbaru, tekanan STOP tidak terbawa ke menu
    p = keMmHg(bacaCepat());
    if (p < BUANG_AMAN_MMHG) {
      if (!diBawah) diBawah = millis();
      if (millis() - diBawah >= 1000UL && millis() - mulai >= 2000UL) break;
    } else diBawah = 0;
  }
  katupTutup();
  prescueMembuang(false);
  Serial.printf("# Pembuangan %s, T=%.1f mmHg.\n",
                p < BUANG_AMAN_MMHG ? "selesai" : "TIMEOUT 15 s, periksa tekanan sisa", p);
}

/* ================= ISI, TAHAN, DAN UJI BOCOR ================= */
// Baca tekanan dengan pompa dijeda sebentar, supaya bebas gangguan listrik pompa
float bacaJeda(uint16_t jedaMs = 80, float *rawOut = nullptr, float *sdOut = nullptr) {
  motorMati();
  delay(jedaMs);
  float r, sd; bacaStat(r, sd);
  if(rawOut) *rawOut = r;
  if(sdOut) *sdOut = sd;
  return keMmHg(r);
}

bool isiSampai(float target, int duty) {
  semuaMati();
  if (!isfinite(target) || target < 20 || target > 280 || duty < 1 || duty > 100) {
    Serial.println("# target 20..280, duty 1..100"); return false;
  }
  dutyIsi = duty;
  uint32_t t0 = millis(), cek = t0, log = t0;
  bool berhasil = false, melewati20 = false;
  float patokan = 0;
  const char *hasil = "batas 90 detik";
  uint8_t kode = 1;
  Serial.println("G,fase,detik,T_mmHg");
  if (lewatBatas() || cekBatal()) { akhirOtomatis(); return false; }
  float r0, sd0; bacaStat(r0, sd0);                 // pompa masih mati, rata rata 64 sampel
  float p = keMmHg(r0);
  if (p > target + 2) {
    Serial.printf("# DITOLAK: T=%.2f lebih dari target+2; buang dahulu.\n", p);
    kodeGagal = 4;
    akhirOtomatis();
    return false;
  }
  if (p >= target) {
    Serial.printf("# T=%.2f sudah >= target; tidak memompa.\n", p);
    berhasil = true; hasil = "sudah mencapai target";
  } else {
    melewati20 = p > 20;
    patokan = p;
    uint16_t lamaNyala = (target - p > 20) ? 300 : 80;  // lama pompa menyala per dorongan
    motor(duty);
    uint32_t nyala = millis();
    while (millis() - t0 < 90000UL) {
      if (lewatBatas() || cekBatal()) { hasil = "darurat/batal"; kode = 0; break; }
      if (millis() - nyala < lamaNyala) { delay(2); continue; }
      p = bacaJeda();                                    // pompa dijeda, lalu baca
      uint32_t kini = millis();
      if (p >= target) { berhasil = true; hasil = "target tercapai"; break; }
      if (!melewati20) {
        if (p > 20) { melewati20 = true; cek = kini; patokan = p; }
        else if (kini - t0 >= 30000UL) { hasil = "manset lepas / kebocoran besar: belum >20 dalam 30s"; kode = 2; break; }
      } else if (kini - cek >= 5000UL) {
        if (p - patokan < 2) { hasil = "kenaikan <2 mmHg/5s, cek kebocoran/duty"; kode = 3; break; }
        cek = kini; patokan = p;
      }
      if (kini - log >= 2000UL) {
        log = kini;
        Serial.printf("G,FILL,%.3f,%.3f\n", (kini - t0) / 1000.0f, p);
      }
      lamaNyala = (target - p > 20) ? 300 : 80;          // dekat target, dorongan dipendekkan
      motor(duty);
      nyala = millis();
    }
  }
  motorMati();
  Serial.printf("# G %s; durasi %.3fs, T=%.3f\n", hasil, (millis() - t0) / 1000.0f, p);
  if (!berhasil && !dibatalkan) kodeGagal = kode;
  akhirOtomatis();
  return berhasil;
}

bool siapPadaTarget(float target, int duty) {
  if (!isiSampai(target, duty)) return false;
  Serial.printf("# Menunggu stabilisasi tekanan selama %.1f detik.\n", WAKTU_STABILISASI_L_MS / 1000.0f);
  uint32_t stabilMulai = millis();
  while (millis() - stabilMulai < WAKTU_STABILISASI_L_MS) {
    if (lewatBatas() || cekBatal()) { akhirOtomatis(); return false; }
    delay(2);
  }
  float p = keMmHg(bacaCepat());
  if (p > target + 2) {
    Serial.printf("# T=%.2f masih melebihi target+2; membuang tekanan dengan pulsa katup.\n", p);
    uint32_t buangMulai = millis();
    while (p > target + 2 && millis() - buangMulai < BATAS_BUANG_L_MS) {
      if (lewatBatas() || cekBatal()) { akhirOtomatis(); return false; }
      katupBuka();
      delay(8);
      katupTutup();
      delay(200);
      p = keMmHg(bacaCepat());
    }
    katupTutup();
    if (p > target + 2) {
      Serial.printf("# DITOLAK: T=%.2f masih melebihi target+2 setelah pelepasan.\n", p);
      kodeGagal = 5;
      akhirOtomatis();
      return false;
    }
    Serial.printf("# Pelepasan koreksi selesai, T=%.2f mmHg.\n", p);
  }
  return true;
}

// L: isi ke target, stabil 120 s, rekam 60 s, laju bocor dari regresi linear. Batas 5 mmHg/menit.
void ujiTahan(float target, int duty) {
  portENTER_CRITICAL(&prescueMux);
  prescueLive.modeTarget=target;
  prescueLive.lPhase=1;
  prescueLive.modeStarted=millis();
  portEXIT_CRITICAL(&prescueMux);
  if (!siapPadaTarget(target, duty)) return;
  Serial.println("L,fase,detik,T_mmHg");
  uint32_t mulai = millis(), sampel = mulai;
  portENTER_CRITICAL(&prescueMux);
  prescueLive.lPhase=2;
  prescueLive.modeStarted=mulai;
  portEXIT_CRITICAL(&prescueMux);
  while (millis() - mulai < 120000UL) {
    if (lewatBatas() || cekBatal()) { akhirOtomatis(); return; }
    if (millis() - sampel >= 200) {
      sampel = millis();
      Serial.printf("L,SETTLE,%.3f,%.3f\n", (sampel - mulai) / 1000.0f, keMmHg(bacaCepat()));
    }
    delay(2);
  }
  mulai = millis();
  sampel = mulai;
  portENTER_CRITICAL(&prescueMux);
  prescueLive.lPhase=3;
  prescueLive.modeStarted=mulai;
  portEXIT_CRITICAL(&prescueMux);
  unsigned long n = 0;
  double rataT = 0, rataP = 0, sTT = 0, sTP = 0;
  float awal = 0, akhir = 0;
  for (;;) {
    if (lewatBatas() || cekBatal()) { akhirOtomatis(); return; }
    uint32_t kini = millis();
    if (n == 0 || kini - sampel >= 200) {
      sampel = kini;
      akhir = keMmHg(bacaCepat());
      double t = (kini - mulai) / 1000.0;
      if (n == 0) awal = akhir;
      ++n;
      double dt = t - rataT, dp = akhir - rataP;
      rataT += dt / n;
      rataP += dp / n;
      sTT += dt * (t - rataT);
      sTP += dt * (akhir - rataP);
      Serial.printf("L,RECORD,%.3f,%.3f\n", t, akhir);
      if (kini - mulai >= 60000UL) break;
    }
    delay(2);
  }
  double bocor = -60.0 * sTP / sTT;
  const bool lolos = bocor <= BATAS_BOCOR;
  Serial.printf("# L awal=%.3f akhir=%.3f n=%lu bocor bertanda=%.4f mmHg/menit: %s (<=5)\n",
                awal, akhir, n, bocor, lolos ? "LOLOS" : "GAGAL");
  if (bocor < 0) Serial.println("# Laju negatif berarti tekanan naik; periksa kestabilan suhu/tekanan sebelum menafsirkan hasil.");
  portENTER_CRITICAL(&prescueMux);
  prescueLive.hJenis='L'; prescueLive.hTarget=target;
  prescueLive.hBocor=(float)bocor; prescueLive.hLolos=lolos;
  portEXIT_CRITICAL(&prescueMux);
  akhirOtomatis();
}

// E: isi ke target lalu tahan sampai durasi detik. Pompa ON bila <= target-1, OFF bila >= target.
void ujiPertahankan(float target, float durasi, int duty) {
  portENTER_CRITICAL(&prescueMux);
  prescueLive.ePhase=1;
  prescueLive.modeTarget=target;
  prescueLive.refillCount=0;
  prescueLive.holdStarted=0;
  portEXIT_CRITICAL(&prescueMux);
  if (!siapPadaTarget(target, duty)) return;
  Serial.println("# Vpin_V = kalM*raw+kalC, estimasi kalibrasi, BUKAN multimeter; satu sampel dengan T.");
  Serial.println("E,detik,T_mmHg,Vpin_V,jumlah_tambah,toleransi_2mmHg");
  uint32_t mulai = millis(), log = mulai;
  portENTER_CRITICAL(&prescueMux);
  prescueLive.holdStarted=mulai;
  prescueLive.ePhase=2;
  portEXIT_CRITICAL(&prescueMux);
  unsigned long jumlah = 0, nLog = 0;
  double jumlahP = 0;
  bool pertama = true, gagal = false;
  float p = target;
  while (millis() - mulai < (uint32_t)(durasi * 1000)) {
    if (lewatBatas() || cekBatal()) break;
    float r, sd; bacaStat(r, sd);
    p = keMmHg(r);                              // pompa mati, bacaan bersih
    if (p <= target - 1) {                      // tekanan turun, perlu ditambah
      ++jumlah;
      uint32_t tambahMulai = millis();
      portENTER_CRITICAL(&prescueMux);
      prescueLive.ePhase=3;
      prescueLive.refillCount=jumlah;
      portEXIT_CRITICAL(&prescueMux);
      while (p < target) {
        if (lewatBatas() || cekBatal()) break;
        if (millis() - tambahMulai >= 30000UL) { gagal = true; break; }
        motor(duty);
        delay(60);                              // dorongan pendek
        p = bacaJeda(80, &r, &sd);              // T/raw/sd dari sampel yang sama
      }
      motorMati();
      if (gagal) { Serial.println("# E gagal: 30 detik menambah tanpa mencapai target"); break; }
      if (dibatalkan) break;
      portENTER_CRITICAL(&prescueMux);
      prescueLive.ePhase=2;
      portEXIT_CRITICAL(&prescueMux);
    }
    uint32_t kini = millis();
    if (pertama || kini - log >= 1000UL) {
      pertama = false; log = kini;
      float vpin = kalM*r+kalC;
      jumlahP += p; ++nLog;
      Serial.printf("E,%.3f,%.3f,%.4f,%lu,%s\n", (kini - mulai) / 1000.0f, p, vpin, jumlah,
                    fabsf(p - target) <= 2 ? "OK" : "DI_LUAR");
    }
    delay(20);
  }
  const uint32_t lama = millis() - mulai;
  Serial.printf("# E selesai, durasi %.3fs, jumlah penambahan=%lu, rata rata %.2f mmHg\n",
                lama / 1000.0f, jumlah, nLog ? jumlahP / nLog : 0.0);
  if (gagal) kodeGagal = 6;
  else if (!dibatalkan) {
    portENTER_CRITICAL(&prescueMux);
    prescueLive.hJenis='E'; prescueLive.hTarget=target;
    prescueLive.hRata=nLog ? (float)(jumlahP / nLog) : p;
    prescueLive.hTambah=jumlah; prescueLive.hDetik=lama / 1000UL;
    portEXIT_CRITICAL(&prescueMux);
  }
  akhirOtomatis();
}

/* ================= MODE DENYUT (N) ================= */
const float Q_P[3] = {62, 100, 137};
const float Q_MS[4] = {20, 40, 60, 80};
const float Q_PUNCAK[3][4] = {
  {2.97f, 4.16f, 5.25f, 6.40f},
  {2.78f, 3.84f, 5.38f, 6.78f},
  {1.94f, 3.98f, 4.25f, 5.21f}
};
const float AMP_MAKS = 5.0f;     // target amplop dalam satuan tabel Q
const float A_MIN_OFF = 0.35f;   // amplop dipotong di bawah 35 persen puncak
// Target untuk umpan balik = target tabel / SKALA_Q, dalam satuan amplitudo A (puncak A 2,0 mmHg).
const float SKALA_Q = 2.5f;
// Jumlah bacaan ADC per sampel 10 ms di mode N (rata rata, menurunkan derau acak).
const uint8_t N_ADC_DENYUT = 16;

static hasil_nibp::Perekam perekamN;       // buffer denyut/kualitas, jangan di stack
static hasil_nibp::UmpanBalik umpanBalik;  // bertahan antar run sampai ESP32 restart
static bool adaRunN = false;
static float yAmpSys = 0, yAmpDia = 0;     // SYS/DIA amplop run terakhir (sesudah faktor)
#if PERINTAH_UJI
static int yJumlah = 0;                     // kumpulan data perintah Y
static float yJumS = 0, yJumS2 = 0, yJumD = 0, yJumD2 = 0;   // jumlah G = Omron / amplop
#endif
static float faktorSys = FAKTOR_OMRON_SYS, faktorDia = FAKTOR_OMRON_DIA;  // diganti Z, hanya RAM

float puncakTabel(float ms, float p) {
  p = constrain(p, Q_P[0], Q_P[2]);
  ms = constrain(ms, Q_MS[0], Q_MS[3]);
  uint8_t i = 0, j = 0;
  while (i < 1 && p > Q_P[i + 1]) ++i;
  while (j < 2 && ms > Q_MS[j + 1]) ++j;
  float rp = (p - Q_P[i]) / (Q_P[i + 1] - Q_P[i]);
  float rm = (ms - Q_MS[j]) / (Q_MS[j + 1] - Q_MS[j]);
  float bawah = Q_PUNCAK[i][j] + rm * (Q_PUNCAK[i][j + 1] - Q_PUNCAK[i][j]);
  float atas = Q_PUNCAK[i + 1][j] + rm * (Q_PUNCAK[i + 1][j + 1] - Q_PUNCAK[i + 1][j]);
  return bawah + rp * (atas - bawah);
}

int msUntuk(float puncak, float p) {
  for (int ms = 20; ms <= 80; ms++) {
    if (puncakTabel(ms, p) >= puncak) return ms;
  }
  return 80;
}

uint8_t flagDenyut(float target, float p) {
  uint8_t flags = (p < Q_P[0] || p > Q_P[2]) ? 1 : 0;
  if (target < puncakTabel(Q_MS[0], p)) flags |= 2;
  if (target > puncakTabel(Q_MS[3], p)) flags |= 4;
  return flags;
}

// Satu baris diagnostik setelah pompa mati; dilewati bila buffer serial penuh.
bool logDiagnostikDenyut(float detik, float p, float target, int ms) {
  char line[160];
  int len = snprintf(line, sizeof(line), "DP,%.2f,%.2f,%.2f,%d,%.2f,%.2f,%.2f,%u\n",
    detik, p, target, ms, puncakTabel(ms, p),
    puncakTabel(Q_MS[0], p), puncakTabel(Q_MS[3], p), (unsigned)flagDenyut(target, p));
  if (len <= 0 || len >= (int)sizeof(line) || Serial.availableForWrite() < len) return false;
  Serial.write((const uint8_t *)line, (size_t)len);
  return true;
}

void laporHasilDenyut(const hasil_nibp::Perekam &perekam, bool koreksi, float setSys, float setDia,
                      float HR, float ampSys, float ampDia, bool omronSelesai, bool tekananLayak);

// preset 1 Normal, 2 Hipertensi, 3 Hipotensi, 4 Kustom. SET, nadi, dan rekam 100 Hz.
void modeDenyut(int preset, bool koreksi, float setSys, float setDia, float HR) {
  float SYS = setSys, DIA = setDia;
  float SYSt = SYS, DIAt = DIA;
  // Koreksi ON mengalikan SYS/DIA amplop dengan faktor Omron; rasio dan A_MIN tetap.
  if (koreksi) { SYS *= faktorSys; DIA *= faktorDia; }
  const float rS = RASIO_UMUM_SYS;
  const float rD = RASIO_UMUM_DIA;
  const float aMin = A_MIN_OFF;
  portENTER_CRITICAL(&prescueMux);
  prescueLive.setSys=(int16_t)lroundf(SYSt);
  prescueLive.setDia=(int16_t)lroundf(DIAt);
  prescueLive.hr=(int16_t)lroundf(HR);
  prescueLive.pulseCount=0;
  prescueLive.modeClock=false;
  portEXIT_CRITICAL(&prescueMux);
  hasil_nibp::Perekam &perekam = perekamN;
  perekam.mulai();
  adaRunN = false;
  yAmpSys = SYS; yAmpDia = DIA;
  tekanan_waveform::Estimator tekananKontrol; // hanya pemilih waveform/durasi
  uint32_t estimatorDilewati = 0;
  bool tekananLayak = true;
  Serial.printf("# TARGET diinginkan SYS/DIA=%.0f/%.0f nadi %.0f (preset %d); bukan hasil Omron atau tekanan sensor.\n",
                SYSt, DIAt, HR, preset);
  Serial.printf("# PARAM amplop SYS/DIA=%.1f/%.1f, rasio %.2f/%.2f, A_MIN %.2f; koreksi=%s, faktor %.3f/%.3f.\n",
                SYS, DIA, rS, rD, aMin, koreksi ? "ON" : "OFF", koreksi ? faktorSys : 1.0f, koreksi ? faktorDia : 1.0f);
  Serial.println(PAKAI_WAKTU_MATI ? "# Lama dorongan = waktu mati pompa (10 ms, naik ke 30 ms di atas 100 mmHg) + target x k."
                                 : "# Waktu mati nonaktif: umpan balik cara V4.3.");
  const float zS = sqrtf(-2.0f * logf(rS)), zD = sqrtf(-2.0f * logf(rD));
  float MAP = DIA + FRAKSI_MAP * (SYS - DIA);
  float sAtas = (SYS - MAP) / zS;
  float sBawah = (MAP - DIA) / zD;
  uint32_t jarak = (uint32_t)(60000.0f / HR);
  semuaMati();
  // Kosongkan sistem supaya Omron menolkan diri di tekanan atmosfer
  prescueNVent(1);
  katupBuka();
  uint32_t tBuang = millis();
  while (keMmHg(bacaCepat()) > 0 && millis() - tBuang < 5000) delay(20);
  bool ventTimeout = millis() - tBuang >= 5000UL;
  delay(1000);
  katupTutup();
  prescueNVent(ventTimeout ? 3 : 0);
  Serial.printf("# Pelepasan awal %s, T=%.1f mmHg. Tekan START Omron setelah OLED menampilkan SIAP.\n",
                ventTimeout ? "TIMEOUT/PERIKSA" : "selesai", keMmHg(bacaCepat()));
  Serial.printf("# PARAM amplop HR=%.0f MAP=%.2f sAtas=%.2f sBawah=%.2f; bukan tekanan terukur.\n",
                HR, MAP, sAtas, sBawah);
  Serial.println("# Z,ms_awal,bacaan 10 ms | N,detik,T,rasio,puncak_target,ms");
  Serial.println("# DP,detik,P_sensor_mmHg,amp_target_mmHg,ms,amp_pred_tabel_mmHg,min_tabel_mmHg,max_tabel_mmHg,flags");
  uint32_t t0 = millis(), berikutDenyut = t0, berikutSampel = t0, awalBaris = 0, totalNyala = 0;
  portENTER_CRITICAL(&prescueMux);
  prescueLive.modeStarted=t0;
  prescueLive.modeClock=true;
  portEXIT_CRITICAL(&prescueMux);
  float buf[10]; uint8_t n = 0;
  float pTerakhir = 0;
  bool pernahTinggi = false;

  auto cetakBuf = [&]() {
    if (n == 0) return;
    Serial.printf("Z,%lu", (unsigned long)awalBaris);
    for (uint8_t i = 0; i < n; i++) Serial.printf(",%.1f", buf[i]);
    Serial.println();
    n = 0;
  };

  float pDenyutLalu = 0;
  bool omronSelesai = false;
  uint32_t diagnostikDilewati = 0;
  // Dorongan terakhir, untuk dicocokkan dengan amplitudo A-nya
  float pMaksRun = 0;
  uint32_t tMaksRun = 0;
  uint32_t dorongTs = 0; float dorongP = 0, dorongTargetA = 0; int dorongMs = 0; bool dorongKempis = false;
  int jumlahBelajar = 0, jumlahMsMaks = 0;
  while (millis() - t0 < 120000UL) {
    uint32_t kini = millis();
    if ((int32_t)(kini - berikutSampel) >= 0) {          // sampel 100 Hz
      berikutSampel += 10;
      uint32_t j = 0;
      for (uint8_t i = 0; i < N_ADC_DENYUT; i++) j += analogRead(PIN_SENSOR);
      float raw = j / (float)N_ADC_DENYUT;
      prescueNoteRaw(raw, -1.0f);
      pTerakhir = keMmHg(raw);
      perekam.sampel(kini - t0, pTerakhir);
      tekananKontrol.sampel(kini - t0, pTerakhir);
      if (isfinite(pTerakhir) && pTerakhir > pMaksRun) { pMaksRun = pTerakhir; tMaksRun = kini - t0; }
      hasil_nibp::Denyut dBaru;
      while (perekam.ambilBaru(dBaru)) {   // amplitudo denyut terakhir sudah terukur
        // Umpan balik tetap belajar dari denyut berflag 2, 8, dan 32. Yang ditolak hanya
        // data kurang, terpotong, atau nonfinite (1, 4, 16, 64).
        const uint16_t tolak = hasil_nibp::PRA_KURANG | hasil_nibp::PASCA_KURANG |
                               hasil_nibp::NONFINITE | hasil_nibp::TERPOTONG;
        bool layak = (dBaru.flags & tolak) == 0;
        if (dBaru.ts == dorongTs && dorongKempis && layak &&
            umpanBalik.belajar(dorongP, dorongMs, dorongTargetA, dBaru.amp)) ++jumlahBelajar;
      }
      if (n == 0) awalBaris = kini - t0;
      buf[n++] = pTerakhir;
      if (n == 10) {
        cetakBuf();
        if (lewatBatas() || cekBatal()) break;
      }
    }
    if ((int32_t)(kini - berikutDenyut) >= 0) {          // satu denyut
      berikutDenyut += jarak;
      float p = pTerakhir;
      if (p > 60) pernahTinggi = true;
      bool dibuang = pernahTinggi && (p < 20 || pDenyutLalu - p > 20);
      if (dibuang) { cetakBuf(); omronSelesai = true; Serial.println("# Omron selesai membuang."); break; }
      pDenyutLalu = p;
      // Tekanan pemilih amplop dari estimator median; bila belum siap, denyut dilewati.
      if (!tekananKontrol.baca(millis() - t0, p)) {
        ++estimatorDilewati;
        // Hanya membatalkan HITUNG ESP bila terjadi lebih dari 1 s setelah puncak Omron.
        if (pernahTinggi && (millis() - t0) - tMaksRun > 1000) tekananLayak = false;
        if (lewatBatas() || cekBatal()) break;
        continue;
      }
      float z = (p - MAP) / (p >= MAP ? sAtas : sBawah);
      float a = expf(-0.5f * z * z);
      float target = 0; int ms = 0;
      if (p >= 20 && a >= aMin) {
        target = a * AMP_MAKS;
        ms = umpanBalik.ms(target / SKALA_Q, p, msUntuk(target, p));
        if (ms >= hasil_nibp::UmpanBalik::MS_MAKS) ++jumlahMsMaks;
        cetakBuf();
        if (lewatBatas() || cekBatal()) break;
        perekam.dorongMulai(millis() - t0);       // garis dasar dari 300 ms sebelum dorongan
        dorongTs = millis() - t0;
        perekam.dorongAktif(dorongTs);            // timestamp nyata setelah komputasi fit
        dorongP = p; dorongTargetA = target / SKALA_Q; dorongMs = ms;
        dorongKempis = pernahTinggi && p < pMaksRun - 5;   // belajar hanya saat Omron mengempis
        motor(100); delay(20);                    // hentakan awal
        if (ms > 20) { motor(80); delay(ms - 20); }
        motorMati();
        perekam.dorongSelesai(millis() - t0);     // amplitudo dari 150 ms sesudahnya
        totalNyala += ms;
        portENTER_CRITICAL(&prescueMux);
        ++prescueLive.pulseCount;
        portEXIT_CRITICAL(&prescueMux);
        berikutSampel = millis();
        if (!logDiagnostikDenyut((millis() - t0) / 1000.0f, p, target, ms)) ++diagnostikDilewati;
      }
      Serial.printf("N,%.2f,%.2f,%.2f,%.2f,%d\n", (millis() - t0) / 1000.0f, p, a, target, ms);
    }
  }
  motorMati();
  cetakBuf();
  perekam.tutup();
  Serial.printf("# Mode denyut selesai, total pompa menyala %.1f s\n", totalNyala / 1000.0f);
  // Kosongkan sisa tekanan setelah Omron selesai
  prescueNVent(2);
  katupBuka();
  tBuang = millis();
  while (keMmHg(bacaCepat()) > 0 && millis() - tBuang < 5000) delay(20);
  bool postTimeout = millis() - tBuang >= 5000UL;
  delay(1000);
  katupTutup();
  prescueNVent((ventTimeout || postTimeout) ? 3 : 0);
  Serial.printf("# Pelepasan akhir %s.\n", postTimeout ? "TIMEOUT/PERIKSA" : "selesai");
  akhirOtomatis();
  Serial.printf("# DP dilewati (TX penuh/format): %lu\n", (unsigned long)diagnostikDilewati);
  Serial.printf("# Estimator waveform dilewati: %lu; tekanan layak=%d\n", (unsigned long)estimatorDilewati, tekananLayak ? 1 : 0);
  Serial.printf("# Umpan balik: %d denyut dipelajari, %d dorongan mentok %d ms.\n",
                jumlahBelajar, jumlahMsMaks, hasil_nibp::UmpanBalik::MS_MAKS);
  Serial.print(PAKAI_WAKTU_MATI ? "# Tabel umpan balik (tekanan:k ms per mmHg A, di luar waktu mati)"
                                : "# Tabel umpan balik (tekanan:ms per mmHg A, cara V4.3)");
  for (int b = 0; b < hasil_nibp::UmpanBalik::JUMLAH_PITA; b++)
    if (umpanBalik.nilai(b) > 0) Serial.printf(" %d:%.1f", hasil_nibp::UmpanBalik::pitaBawah(b), umpanBalik.nilai(b));
  Serial.println();
  if (jumlahMsMaks > 3) Serial.printf("# PERINGATAN: dorongan sering mentok %d ms; pompa terlalu lemah, cek catu.\n", hasil_nibp::UmpanBalik::MS_MAKS);
  adaRunN = !dibatalkan;
  laporHasilDenyut(perekam, koreksi, SYSt, DIAt, HR, SYS, DIA, omronSelesai, tekananLayak);
}

// HITUNG ESP = osilometri eksperimental dari denyut sensor simulator (hasil_nibp.h), hanya di serial.
// Bukan hasil Omron atau pengukuran medis. OLED menampilkan rentang bacaan seharusnya dari SET.
void laporHasilDenyut(const hasil_nibp::Perekam &perekam, bool koreksi, float setSys, float setDia,
                      float HR, float ampSys, float ampDia, bool omronSelesai, bool tekananLayak) {
  if (dibatalkan) {
    Serial.println("# Hasil tidak dihitung karena mode N dibatalkan atau berhenti darurat.");
    return;
  }
  hasil_nibp::Hasil h;
  bool espOk = perekam.hitung(h, omronSelesai);
  if (!tekananLayak) { espOk = false; h.valid = false; h.alasan = "estimator waveform tidak layak selama tekanan tinggi"; }

  Serial.println("A,detik,T_mmHg,amplitudo_mmHg,fase_kempis");
  for (int i = 0; i < perekam.jumlahTerekam(); i++) {
    const hasil_nibp::Denyut &d = perekam.denyut(i);
    Serial.printf("A,%.2f,%.2f,%.2f,%d\n", d.ts / 1000.0f, d.p, d.amp,
                  d.ts >= perekam.waktuPuncak() + hasil_nibp::JEDA_PUNCAK_MS ? 1 : 0);
  }
  Serial.println("AQ,detik,pra_n,pra_outlier,pra_rms_inlier,pra_rms_semua,pasca_n,pasca_mean,pasca_peak,flags");
  for (int i = 0; i < perekam.jumlahTerekam(); i++) {
    const hasil_nibp::Denyut &d = perekam.denyut(i);
    Serial.printf("AQ,%.2f,%u,%u,%.3f,%.3f,%u,%.3f,%.3f,%u\n", d.ts / 1000.0f,
                  (unsigned)d.praN, (unsigned)d.praOutlier, d.praRms, d.praRmsSemua,
                  (unsigned)d.pascaN, d.amp, d.pascaPeak, (unsigned)d.flags);
  }
  Serial.printf("# HQ valid=%d sys_cross=%d dia_cross=%d\n", espOk ? 1 : 0, h.sysOk ? 1 : 0, h.diaOk ? 1 : 0);
  Serial.println("# ---------- HASIL N (bench, bukan medis) ----------");
  Serial.printf("# SET %.0f/%.0f nadi %.0f, amplop %.1f/%.1f, koreksi %s\n",
                setSys, setDia, HR, ampSys, ampDia, koreksi ? "ON" : "OFF");
  if (espOk) {
    char s1[12], s2[12], s3[12];
    if (h.sysOk) snprintf(s1, sizeof(s1), "%.1f", h.sys); else strcpy(s1, "--");
    if (h.diaOk) snprintf(s2, sizeof(s2), "%.1f", h.dia); else strcpy(s2, "--");
    if (h.nadiOk) snprintf(s3, sizeof(s3), "%.1f", h.nadi); else strcpy(s3, "--");
    Serial.printf("# HITUNG ESP (rasio %.2f/%.2f): SYS %s, DIA %s, MAP %.1f, nadi %s\n",
                  hasil_nibp::RASIO_SYS, hasil_nibp::RASIO_DIA, s1, s2, h.map, s3);
    Serial.printf("# %d denyut fase kempis, amplitudo maks %.2f mmHg, kempis %.2f mmHg/s\n",
                  h.jumlah, h.ampMaks, h.kempis);
    if (h.sysOk && h.diaOk)
      Serial.printf("# Perkiraan layar Omron (HITUNG ESP / faktor %.3f/%.3f): %.0f/%.0f\n",
                    faktorSys, faktorDia, h.sys / faktorSys, h.dia / faktorDia);
  } else {
    Serial.printf("# HITUNG ESP gagal: %s (%d denyut).\n", h.alasan, h.jumlah);
  }
  if (!omronSelesai) Serial.println("# Catatan: N berhenti karena batas 120 s, Omron mungkin belum selesai.");
  Serial.println("H,set_sys,set_dia,koreksi,esp_sys,esp_dia,esp_map,esp_nadi,denyut,kempis,amp_maks");
  Serial.printf("H,%.0f,%.0f,%d,", setSys, setDia, koreksi ? 1 : 0);
  if (espOk && h.sysOk) Serial.printf("%.1f,", h.sys); else Serial.print("NA,");
  if (espOk && h.diaOk) Serial.printf("%.1f,", h.dia); else Serial.print("NA,");
  if (espOk) Serial.printf("%.1f,", h.map); else Serial.print("NA,");
  if (espOk && h.nadiOk) Serial.printf("%.1f,", h.nadi); else Serial.print("NA,");
  Serial.printf("%d,", h.jumlah);
  if (espOk) Serial.printf("%.2f,%.2f\n", h.kempis, h.ampMaks); else Serial.println("NA,NA");

  portENTER_CRITICAL(&prescueMux);
  prescueLive.hJenis='N';
  prescueLive.hSelesai=omronSelesai;
  prescueLive.hSys=(int16_t)lroundf(setSys);
  prescueLive.hDia=(int16_t)lroundf(setDia);
  prescueLive.hHr=(int16_t)lroundf(HR);
  portEXIT_CRITICAL(&prescueMux);
}

/* ================= PERINTAH UJI (PERINTAH_UJI 1) ================= */
#if PERINTAH_UJI
bool bacaArgumen(const String &b, float *nilai, int minimal, int maksimal, int &jumlah);

// Y:sys,dia = angka layar Omron dari run N terakhir. ESP menghitung G = Omron / amplop run itu,
// merata ratanya, dan menyarankan faktor = 1 / G. Y = tampilkan rata rata. Y:0 = hapus kumpulan.
void perintahY(const String &b, int titikDua) {
  if (titikDua > 0) {
    float a[2]; int n;
    if (!bacaArgumen(b, a, 1, 2, n)) { Serial.println("# Format Y, Y:0, atau Y:sys,dia (angka Omron)."); return; }
    if (n == 1 && a[0] == 0) {
      yJumlah = 0; yJumS = yJumS2 = yJumD = yJumD2 = 0;
      Serial.println("# Kumpulan data Y dihapus."); return;
    }
    if (n != 2 || a[1] <= 0 || a[0] <= a[1]) { Serial.println("# Format Y:sys,dia, contoh Y:118,72."); return; }
    if (!adaRunN || yAmpSys <= 0 || yAmpDia <= 0) {
      Serial.println("# Tidak dicatat: belum ada run N baru yang selesai normal (satu Y untuk satu run)."); return;
    }
    float gs = a[0] / yAmpSys, gd = a[1] / yAmpDia;
    ++yJumlah; yJumS += gs; yJumS2 += gs * gs; yJumD += gd; yJumD2 += gd * gd;
    adaRunN = false;
    Serial.printf("# Omron %.0f/%.0f, amplop run itu %.1f/%.1f: G SYS %.3f, DIA %.3f\n",
                  a[0], a[1], yAmpSys, yAmpDia, gs, gd);
    Serial.printf("Y,%.0f,%.0f,%.1f,%.1f,%.3f,%.3f\n", a[0], a[1], yAmpSys, yAmpDia, gs, gd);
  }
  if (yJumlah == 0) { Serial.println("# Belum ada data Y."); return; }
  float mS = yJumS / yJumlah, mD = yJumD / yJumlah;
  float sdS = yJumlah > 1 ? sqrtf(fmaxf(0.0f, (yJumS2 - yJumlah * mS * mS) / (yJumlah - 1))) : 0;
  float sdD = yJumlah > 1 ? sqrtf(fmaxf(0.0f, (yJumD2 - yJumlah * mD * mD) / (yJumlah - 1))) : 0;
  Serial.printf("# Rata rata %d data: G SYS %.3f +/- %.3f, DIA %.3f +/- %.3f\n", yJumlah, mS, sdS, mD, sdD);
  Serial.printf("# Saran faktor Z:%.3f,%.3f (sekarang %.3f/%.3f). Bila sudah tetap, tulis ke FAKTOR_OMRON_SYS/DIA.\n",
                1.0f / mS, 1.0f / mD, faktorSys, faktorDia);
}

void perintahZ(const String &b) {
  float a[2]; int n;
  if (b.length() == 1) Serial.printf("# Faktor koreksi ON sekarang %.3f/%.3f (SYS/DIA).\n", faktorSys, faktorDia);
  else if (!bacaArgumen(b, a, 2, 2, n) || a[0] < FAKTOR_MIN || a[0] > FAKTOR_MAKS ||
           a[1] < FAKTOR_MIN || a[1] > FAKTOR_MAKS)
    Serial.println("# Format Z:sys,dia, contoh Z:0.82,0.87; rentang 0.60 sampai 1.40.");
  else {
    faktorSys = a[0]; faktorDia = a[1];
    Serial.printf("# Faktor koreksi ON diganti %.3f/%.3f; hanya RAM, hilang saat restart.\n", faktorSys, faktorDia);
  }
}

void bacaTekanan() {
  float r, sd; bacaStat(r, sd);
  Serial.printf("# tekanan = %.2f mmHg, mentah %.1f, simpangan %.2f, %s\n",
                keMmHg(r), r, sd, sd < BATAS_GOYANG ? "stabil" : "goyang");
  if (r < 50) Serial.println("# catatan: di bawah jangkauan ADC, normal pada tekanan atmosfer");
}

// O: buka katup sampai x atau STOP, paling lama 15 detik; cetak T tiap 200 ms.
void bukaKatupManual() {
  if ((int32_t)(millis() - katupManualBolehDibuka) < 0) {
    Serial.printf("# katup masih jeda, tunggu %lu ms.\n", (unsigned long)(katupManualBolehDibuka - millis()));
    return;
  }
  motorMati();
  Serial.printf("# katup terbuka, duty %u persen. Ketik x untuk menutup; maksimum 15 detik.\n", DUTY_KATUP);
  katupBuka();
  uint32_t mulai = millis(), sampel = mulai;
  while (millis() - mulai < DURASI_BUKA_MANUAL_MS) {
    if (cekBatal()) break;
    uint32_t kini = millis();
    if (kini - sampel >= 200UL) {
      sampel = kini;
      Serial.printf("T,%.3f\n", keMmHg(bacaCepat()));
    }
    delay(2);
  }
  katupTutup();
  katupManualBolehDibuka = millis() + JEDA_KATUP_MANUAL_MS;
  Serial.println("# katup tertutup");
}
#endif

/* ================= PERINTAH ================= */
// Semua ruas harus angka finite lengkap; tidak menerima koma kosong/argumen tambahan.
bool bacaArgumen(const String &b, float *nilai, int minimal, int maksimal, int &jumlah) {
  jumlah = 0;
  if (b.length() < 3 || b.charAt(1) != ':') return false;
  const char *s = b.c_str() + 2;
  for (;;) {
    while (isspace((unsigned char)*s)) ++s;
    if (!*s || jumlah >= maksimal) return false;
    char *akhir;
    float v = strtof(s, &akhir);
    if (akhir == s || !isfinite(v)) return false;
    while (isspace((unsigned char)*akhir)) ++akhir;
    nilai[jumlah++] = v;
    if (!*akhir) return jumlah >= minimal;
    if (*akhir != ',') return false;
    s = akhir + 1;
  }
}

bool dutyValid(float d) { return d >= 1 && d <= 100 && floorf(d) == d; }
static bool bulat(float v) { return floorf(v) == v; }

// N | N:p | N:p,k | N:sys,dia,nadi | N:sys,dia,nadi,k. p 1..3, k 0 (OFF) atau 1 (ON, bawaan).
bool parseDenyut(const String &b, int &preset, bool &koreksi, float &sys, float &dia, float &hr) {
  preset = 1; koreksi = true;
  if (b.length() == 1) {
    sys = panel::PRESET_TETAP[0].sys; dia = panel::PRESET_TETAP[0].dia; hr = panel::PRESET_TETAP[0].hr;
    return true;
  }
  float a[4]; int n;
  if (!bacaArgumen(b, a, 1, 4, n)) return false;
  for (int i = 0; i < n; i++) if (!bulat(a[i])) return false;
  if (n <= 2) {
    if (a[0] < 1 || a[0] > 3) return false;
    if (n == 2) { if (a[1] != 0 && a[1] != 1) return false; koreksi = a[1] == 1; }
    preset = (int)a[0];
    const panel::Preset &p = panel::PRESET_TETAP[preset - 1];
    sys = p.sys; dia = p.dia; hr = p.hr;
    return true;
  }
  if (n == 4) { if (a[3] != 0 && a[3] != 1) return false; koreksi = a[3] == 1; }
  sys = a[0]; dia = a[1]; hr = a[2];
  if (sys < panel::SYS_MIN || sys > panel::SYS_MAKS || dia < panel::DIA_MIN || dia > panel::DIA_MAKS ||
      dia > sys - panel::SELISIH_MIN || hr < panel::HR_MIN || hr > panel::HR_MAKS) return false;
  preset = 4;
  return true;
}

void bantuan() {
  Serial.println("# PRESCUE NIBP Simulator, Kelompok 18. Perintah serial sama dengan menu tombol:");
  Serial.println("# N:1 / N:2 / N:3     Normal 120/80 nadi 75, Hipertensi 150/100 nadi 80, Hipotensi 90/60 nadi 70");
  Serial.println("# N:sys,dia,nadi      Kustom (SBP 80..200, DBP 40..130 dan <= SBP-20, nadi 40..100)");
  Serial.println("#                     koreksi Omron ON; tambah ,0 di akhir untuk OFF");
  Serial.println("# E:150[,detik]       tekanan statis 120/150/200, tahan sampai 300 s");
  Serial.println("# L:150               uji bocor: stabil 120 s, rekam 60 s, batas 5 mmHg/menit");
  Serial.println("# X                   berhenti, sama dengan tombol STOP");
#if PERINTAH_UJI
  Serial.println("# ---- perintah uji (PERINTAH_UJI 1) ----");
  Serial.println("# Y:sys,dia  catat angka Omron setelah run N; Y lihat rata rata dan saran faktor; Y:0 hapus");
  Serial.println("# Z          lihat faktor Omron; Z:sys,dia ganti faktor di RAM (hilang saat restart)");
  Serial.println("# T          baca tekanan; G:150[,duty] isi sampai target lalu tahan; O buka katup 15 s");
#endif
}

void muatKustom() {
  setelan.begin("prescue", true);
  panel::Preset k = { setelan.getShort("ksys", 130), setelan.getShort("kdia", 85), setelan.getShort("khr", 75) };
  setelan.end();
  portENTER_CRITICAL(&prescueMux);
  prescueLive.menu.kustom = k;
  prescueLive.menu.rapikanKustom();
  portEXIT_CRITICAL(&prescueMux);
}

void simpanKustom(const panel::Preset &k) {
  setelan.begin("prescue", false);
  setelan.putShort("ksys", k.sys);
  setelan.putShort("kdia", k.dia);
  setelan.putShort("khr", k.hr);
  setelan.end();
}

void jalankanPerintah(const char *teks) {
  String b = teks;
  b.trim();
  if (b.length() == 0) return;
  const char c = toupper(b.charAt(0));
  Serial.printf("# PERINTAH: %s\n", b.c_str());
  if (c == '?') { bantuan(); return; }
  if (c == 'X') { semuaMati(); Serial.println("# X: pompa mati, katup tertutup."); return; }
#if PERINTAH_UJI
  if (c == 'Y') { perintahY(b, b.indexOf(':')); return; }
  if (c == 'Z') { perintahZ(b); return; }
  if (c == 'T') { bacaTekanan(); return; }
#endif

  // Periksa argumen sebelum alat bekerja.
  int preset = 1; bool koreksi = true; float sys = 120, dia = 80, hr = 75;
  float a[3] = {150, 300, (float)dutyIsi}; int n = 0;
  if (c == 'N') {
    if (!parseDenyut(b, preset, koreksi, sys, dia, hr)) {
      Serial.println("# Format N, N:1/2/3[,0/1], atau N:sys,dia,nadi[,0/1]."); return;
    }
  } else if (c == 'E') {
    if (!bacaArgumen(b, a, 1, 3, n) || a[0] < 20 || a[0] > 280 || (n >= 2 && (a[1] <= 0 || a[1] > 300)) ||
        (n >= 3 && !dutyValid(a[2]))) { Serial.println("# Format E:target[,detik[,duty]], target 20..280, detik maks 300."); return; }
    if (n < 2) a[1] = 300;
    if (n < 3) a[2] = dutyIsi;
  } else if (c == 'L'
#if PERINTAH_UJI
             || c == 'G'
#endif
            ) {
    if (!bacaArgumen(b, a, 1, 2, n) || a[0] < 20 || a[0] > 280 || (n >= 2 && !dutyValid(a[1]))) {
      Serial.printf("# Format %c:target[,duty], target 20..280.\n", c); return;
    }
    a[2] = n >= 2 ? a[1] : dutyIsi;
#if PERINTAH_UJI
  } else if (c == 'O') {
    // tanpa argumen
#endif
  } else {
    Serial.println("# Perintah tidak dikenal, ketik ? untuk daftar perintah.");
    return;
  }

  PrescueBusyGuard guard(c);
  dibatalkan = false; darurat = false; kodeGagal = 0;
  portENTER_CRITICAL(&prescueMux); prescueLive.hJenis = 0; portEXIT_CRITICAL(&prescueMux);
  if (c == 'N') modeDenyut(preset, koreksi, sys, dia, hr);
  else if (c == 'E') ujiPertahankan(a[0], a[1], (int)a[2]);
  else if (c == 'L') ujiTahan(a[0], (int)a[2]);
#if PERINTAH_UJI
  else if (c == 'G') isiSampai(a[0], (int)a[2]);
  else if (c == 'O') bukaKatupManual();
#endif

  portENTER_CRITICAL(&prescueMux);
  if (darurat) prescueLive.hJenis = 'D';
  else if (!dibatalkan && kodeGagal) { prescueLive.hJenis = 'G'; prescueLive.hKode = kodeGagal; }
  portEXIT_CRITICAL(&prescueMux);
  // STOP, darurat, atau akhir E/L: buang sampai di bawah 5 mmHg sesuai spesifikasi tombol.
  if (c != 'O' && (dibatalkan || c == 'E' || c == 'L')) buangSampaiAman();
}

void setup() {
  for (uint8_t pin : panelPins) pinMode(pin, INPUT_PULLUP);
  Serial.begin(115200);
  pwmSetup();
  semuaMati();
  pinMode(PIN_LED, OUTPUT);
  digitalWrite(PIN_LED, LOW);
  delay(400);
  hitungKoefisien();
  analogReadResolution(12);
  analogSetAttenuation(ADC_11db);
  muatKustom();
  // Core 0, prioritas rendah: OLED tidak boleh mengganggu loop yang mengatur waktu denyut.
  if (xTaskCreatePinnedToCore(prescueOledTask, "prescue_oled", 4096, nullptr, 0, nullptr, 0) != pdPASS)
    Serial.println("# OLED OFF: task gagal; alat tetap bisa dipakai lewat serial.");
  Serial.printf("\n# PRESCUE siap. Faktor Omron %.2f/%.2f, pin pompa=%d katup=%d sensor=%d\n",
                faktorSys, faktorDia, PIN_MOTOR, PIN_KATUP, PIN_SENSOR);
  bantuan();
}

void loop() {
  while (Serial.available()) serialInput.feed((uint8_t)Serial.read(), millis());
  serialInput.timeout(millis());
  const uint8_t key = panel::satuTombol(samplePanel());
  if (serialInput.stop) {
    semuaMati();
    Serial.println("# X: pompa mati, katup tertutup.");
    serialInput.reset();
  }
  char perintah[96] = {0};
  bool simpan = false;
  panel::Preset kustom = {0, 0, 0};
  portENTER_CRITICAL(&prescueMux);
  if (serialInput.ready[0]) {
    strncpy(perintah, serialInput.ready, sizeof(perintah) - 1);
  } else if (key && shownIdle && shownVersi == prescueLive.menu.versi &&
             shownHasil == (prescueLive.hJenis != 0) && (uint32_t)(millis() - shownAt) < 1200UL) {
    if (prescueLive.hJenis) {
      // Halaman hasil: OK atau STOP kembali ke menu.
      if (key == panel::Select || key == panel::Stop) { prescueLive.hJenis = 0; ++prescueLive.menu.versi; }
    } else {
      const char *c = prescueLive.menu.press(key);
      if (c) strncpy(perintah, c, sizeof(perintah) - 1);
    }
    if (prescueLive.menu.simpan) { prescueLive.menu.simpan = false; simpan = true; kustom = prescueLive.menu.kustom; }
  }
  portEXIT_CRITICAL(&prescueMux);
  if (serialInput.ready[0]) serialInput.reset();
  if (simpan) simpanKustom(kustom);
  if (!perintah[0]) { prescueIdleSample(); delay(10); return; }
  jalankanPerintah(perintah);
}
