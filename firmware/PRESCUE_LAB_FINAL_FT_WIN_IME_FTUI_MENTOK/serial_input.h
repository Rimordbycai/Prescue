#pragma once
#include <stdint.h>
#include <string.h>

// Idle UART input: one printable command per line, with an immediate X stop.
struct SerialLineInput {
  char line[96]={0}, ready[96]={0};
  unsigned length=0;
  bool discard=false, stop=false;
  uint32_t lastByte=0;
  void clearLine(){length=0;line[0]=0;discard=false;}
  void reset(){clearLine();ready[0]=0;stop=false;}
  void finish(){
    if(!discard && length && !stop){line[length]=0;strcpy(ready,line);}
    clearLine();
  }
  // Read the currently available batch before dispatch so X wins even after a complete line.
  void feed(uint8_t c, uint32_t now){
    lastByte=now;
    if(c=='x' || c=='X'){
      stop=true;ready[0]=0;clearLine();return;
    }
    if(stop) return;
    if(c=='\r' || c=='\n'){finish();return;}
    if(c<32 || c>126 || length+1>=sizeof(line)) discard=true;
    if(!discard) line[length++]=(char)c;
  }
  void timeout(uint32_t now){if((length || discard) && (uint32_t)(now-lastByte)>=1000) finish();}
};
