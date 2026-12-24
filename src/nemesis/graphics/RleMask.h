#pragma once

class BlendTableCache;
class CBitmap;
class Rect32;

void __stdcall DrawRleMaskIndexed8(CBitmap* surface, int unused2, int unused3, const Rect32* clip, unsigned char* color, const Rect32* bounds, const unsigned char* runs, int unused8);
void __stdcall DrawRleMask555(CBitmap* surface, int unused2, int unused3, const Rect32* clip, unsigned char* color, const Rect32* bounds, const unsigned char* runs, int unused8);
void __stdcall DrawRleMask565(CBitmap* surface, int unused2, int unused3, const Rect32* clip, unsigned char* color, const Rect32* bounds, const unsigned char* runs, int unused8);
void __stdcall DrawRleMask24Bit(CBitmap* surface, int unused2, int unused3, const Rect32* clip, unsigned char* color, const Rect32* bounds, const unsigned char* runs, int unused8);
void __stdcall DrawRleMask32Bit(CBitmap* surface, int unused2, int unused3, const Rect32* clip, unsigned char* color, const Rect32* bounds, const unsigned char* runs, int unused8);

extern BlendTableCache* g_blendTableCache;
