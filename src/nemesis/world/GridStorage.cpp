#include "world/GridStorage.h"

namespace
{
constexpr unsigned int GridSignature = 0x47524944u;
constexpr unsigned int WordBitCount = 32;
constexpr unsigned int ShiftCountMask = WordBitCount - 1;
constexpr unsigned int SixteenBitMask = 0xffffu;
constexpr unsigned int TwoBitMask = 3u;
constexpr unsigned int ByteMask = 0xffu;
}

unsigned int PackedGridCellReference::Assign16BitValue(int value)
{
    const unsigned int shift = bitOffset & ShiftCountMask;
    *word &= ~(SixteenBitMask << shift);
    const unsigned int shiftedValue = static_cast<unsigned int>(value) << shift;
    *word |= shiftedValue;
    return shiftedValue;
}

void PackedGridCellReference::Assign2BitValue(unsigned int value)
{
    const unsigned int shift = bitOffset & ShiftCountMask;
    *word &= ~(TwoBitMask << shift);
    *word |= value << shift;
}

unsigned char* StoreDestinationAddressLowByte(unsigned char* destination)
{
    *destination = static_cast<unsigned char>(reinterpret_cast<unsigned int>(destination));
    return destination;
}

void PackedGridCellReference::SetByte(int value)
{
    const unsigned int shift = bitOffset & ShiftCountMask;
    *word &= ~(ByteMask << shift);
    *word |= static_cast<unsigned int>(value) << shift;
}

GridHeader::GridHeader(unsigned int firstValue, unsigned int secondValue,
                       unsigned int fallbackValue, unsigned int finalValue)
    : signature(GridSignature),
      firstInitializationValue(firstValue),
      secondInitializationValue(secondValue),
      fallbackInitializationValue(fallbackValue),
      finalInitializationValue(finalValue == 0 ? fallbackValue : finalValue)
{
}
