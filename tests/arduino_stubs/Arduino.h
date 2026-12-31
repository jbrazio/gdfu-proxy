// Minimum Arduino API to compile src/sx1262.cpp on the host, with a virtual clock.
#pragma once
#include <cstddef>
#include <cstdint>

#define LOW 0
#define HIGH 1
#define INPUT 0
#define OUTPUT 1

extern uint32_t clock_us;
inline uint32_t micros() { return clock_us++; } // busy loops must make progress
inline void delay(uint32_t ms) { clock_us += ms * 1000u; }
inline void pinMode(int, int) {}
inline int digitalRead(int) { return LOW; } // BUSY is always low
inline void digitalWrite(int, int) {}
