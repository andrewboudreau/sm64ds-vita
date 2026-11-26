#pragma once
#include <stdint.h>

bool load_opening_background(const char *directory);
extern "C" {
void SetSubBg0Offset(int x, int y);
void SetSubBg1Offset(int x, int y);
}
uint32_t opening_pixel(unsigned x, unsigned y);
