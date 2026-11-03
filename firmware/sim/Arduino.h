#pragma once
#include <cstdio>
#include <cstdint>
#include <cstring>
#include <cstdarg>
#include <string>
#include <algorithm>
inline uint32_t millis(){ static uint32_t t=0; return t+=16; }
inline void delay(int){}
template<class T> T constrain(T v,T a,T b){return v<a?a:(v>b?b:v);}
struct FakeSerial {
  std::string in, out; size_t pos=0;
  void setRxBufferSize(int){} void begin(int){}
  int available(){ return (int)(in.size()-pos); }
  int read(){ return pos<in.size()? (unsigned char)in[pos++] : -1; }
  size_t write(uint8_t c){ out+=(char)c; return 1; }
  size_t write(const uint8_t*b,size_t n){ out.append((const char*)b,n); return n; }
  size_t print(char c){ out+=c; return 1; }
  size_t print(const char*s){ out+=s; return strlen(s); }
  size_t println(const char*s){ out+=s; out+="\n"; return 0; }
  int printf(const char*f,...){ char b[512]; va_list a; va_start(a,f); int n=vsnprintf(b,512,f,a); va_end(a); out+=b; return n; }
};
extern FakeSerial Serial;
