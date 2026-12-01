#pragma once
// Menu tombol fisik PRESCUE. S1 naik, S2 turun, S3 OK, S4 STOP (semua aktif LOW ke GND).
// Menu utama punya 3 pilihan: Mode denyut (perintah N), Tekanan statis (E), Uji bocor (L).
#include <stdint.h>
#include <stdio.h>

namespace panel {
enum Key : uint8_t { Up=1, Down=2, Select=4, Stop=8 };

struct Buttons {
  uint8_t raw=0, stable=0; uint32_t changed[4]={};
  uint8_t sample(uint8_t mask,uint32_t now){
    uint8_t pressed=0;
    for(unsigned i=0;i<4;i++){
      uint8_t bit=1u<<i;
      if((mask^raw)&bit) changed[i]=now;
      if(((mask^stable)&bit) && uint32_t(now-changed[i])>=30){
        stable^=bit; pressed|=stable&bit;
      }
    }
    raw=mask; return pressed;
  }
};

// Bila dua tombol tertekan bersamaan, hanya satu yang dipakai: STOP, OK, naik, turun.
static inline uint8_t satuTombol(uint8_t edge){
  return (edge&Stop) ? Stop : (edge&Select) ? Select : (edge&Up) ? Up : (edge&Down) ? Down : 0;
}

struct Preset { int16_t sys, dia, hr; };
// Normal, Hipertensi, Hipotensi sesuai spesifikasi. Kustom disimpan di memori ESP32.
static const Preset PRESET_TETAP[3]={{120,80,75},{150,100,80},{90,60,70}};
static const char *const NAMA_PRESET[4]={"Normal","Hipertensi","Hipotensi","Kustom"};
// Batas kustom. Nadi maksimal 100 karena tiap denyut butuh jendela ukur sekitar 600 ms.
static const int16_t SYS_MIN=80, SYS_MAKS=200, DIA_MIN=40, DIA_MAKS=130, SELISIH_MIN=20, HR_MIN=40, HR_MAKS=100;
// Target tekanan statis dan uji bocor, sama dengan perintah yang sudah dipakai: E:t,300,70 dan L:t,70.
static const int16_t TARGET_PILIHAN[3]={120,150,200};

enum Page : uint8_t { Utama=0, PilihDenyut, Kustom, Statis, Bocor };

static inline int16_t batas(int v,int lo,int hi){ return (int16_t)(v<lo?lo:v>hi?hi:v); }

struct Menu {
  uint8_t page=Utama, cursor=0, field=0;   // field Kustom: 0 SBP, 1 DBP, 2 nadi, 3 MULAI
  Preset kustom={130,85,75};
  bool simpan=false;    // nilai kustom berubah, disimpan ke memori di loop
  uint16_t versi=0;     // naik setiap kali tampilan menu berubah
  char cmd[32]={0};

  void rapikanKustom(){
    kustom.sys=batas(kustom.sys,SYS_MIN,SYS_MAKS);
    kustom.dia=batas(kustom.dia,DIA_MIN,DIA_MAKS);
    if(kustom.dia>kustom.sys-SELISIH_MIN) kustom.dia=kustom.sys-SELISIH_MIN;
    kustom.hr=batas(kustom.hr,HR_MIN,HR_MAKS);
  }
  static uint8_t geser(uint8_t c,uint8_t n,uint8_t key){
    return key==Up ? (uint8_t)((c+n-1)%n) : (uint8_t)((c+1)%n);
  }

  // Mengembalikan perintah yang harus dijalankan, atau nullptr bila hanya navigasi.
  const char *press(uint8_t key){
    const char *out=nullptr;
    if(!key) return out;
    ++versi;
    switch(page){
      case Utama:
        if(key==Up || key==Down) cursor=geser(cursor,3,key);
        else if(key==Select){
          static const uint8_t tujuan[3]={PilihDenyut,Statis,Bocor};
          page=tujuan[cursor]; cursor=0; field=0;
        }
        break;
      case PilihDenyut:
        if(key==Up || key==Down) cursor=geser(cursor,4,key);
        else if(key==Select){
          if(cursor<3){ snprintf(cmd,sizeof(cmd),"N:%u,1",cursor+1u); out=cmd; }
          else { page=Kustom; field=0; }
        } else if(key==Stop){ page=Utama; cursor=0; }
        break;
      case Kustom:
        if((key==Up || key==Down) && field<3){
          const int arah = key==Up ? 1 : -1;     // naik = menambah angka
          if(field==0) kustom.sys+=5*arah;
          else if(field==1) kustom.dia+=5*arah;
          else kustom.hr+=5*arah;
          rapikanKustom();
        } else if(key==Select){
          if(field<3) ++field;
          else {
            snprintf(cmd,sizeof(cmd),"N:%d,%d,%d,1",kustom.sys,kustom.dia,kustom.hr);
            out=cmd; page=PilihDenyut; cursor=3; field=0; simpan=true;
          }
        } else if(key==Stop){
          if(field>0) --field; else { page=PilihDenyut; cursor=3; simpan=true; }
        }
        break;
      case Statis:
      case Bocor:
        if(key==Up || key==Down) cursor=geser(cursor,3,key);
        else if(key==Select){
          if(page==Statis) snprintf(cmd,sizeof(cmd),"E:%d,300,70",TARGET_PILIHAN[cursor]);
          else snprintf(cmd,sizeof(cmd),"L:%d,70",TARGET_PILIHAN[cursor]);
          out=cmd;
        } else if(key==Stop){ cursor=page==Statis?1:2; page=Utama; }
        break;
    }
    return out;
  }
};
}
