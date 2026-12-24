#pragma once

class CFileHandlePool;

void SwapMemoryRanges(unsigned char* first, unsigned char* second, unsigned int count);
int CompareUnsignedIntegers(const void* left, const void* right);
int BinarySearchOrInsertionIndex(const void* base, int elementSize, int count, const void* key, int (__cdecl *compare)(const void*, const void*));
int BinarySearchIndicesOrInsertionIndex(int count, CFileHandlePool* key, short (__cdecl *compare)(unsigned int, CFileHandlePool*, void*), void* context);
void BubbleSort(void* base, unsigned int elementSize, unsigned int count, int (*compare)(const void*, const void*));
void QuickSort(void* base, unsigned int elementSize, unsigned int count, int (*compare)(const void*, const void*));
