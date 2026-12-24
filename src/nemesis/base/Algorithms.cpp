#include "base/Algorithms.h"

#include "stl/algorithm.h"

namespace
{
constexpr unsigned int NegativeComparisonLowWord = 0xffffu;
constexpr unsigned int QuickSortSmallRangeLimit = 7;
using ElementComparator = short (__cdecl *)(const void*, const void*);

void ExchangeBytes(unsigned char* first, unsigned char* second, unsigned int count)
{
    for (unsigned int index = 0; index < count; ++index)
    {
        stl::swap(first[index], second[index]);
    }
}

void SortAdjacentElements(
    unsigned char* elements, unsigned int elementSize, unsigned int count, ElementComparator compare)
{
    if (count == 0)
        return;

    bool swapped = true;
    while (--count != 0 && swapped)
    {
        swapped = false;
        unsigned char* left = elements;
        for (unsigned int remaining = count; remaining != 0; --remaining)
        {
            unsigned char* right = left + elementSize;
            if (compare(left, right) > 0)
            {
                swapped = true;
                ExchangeBytes(left, right, elementSize);
            }
            left = right;
        }
    }
}
}

void SwapMemoryRanges(unsigned char* first, unsigned char* second, unsigned int count)
{
    for (unsigned int index = 0; index < count; ++index)
    {
        stl::swap(first[index], second[index]);
    }
}

unsigned int CompareUnsignedIntegers(const unsigned int* left, const unsigned int* right)
{
    if (*left < *right)
        return *left | NegativeComparisonLowWord;

    return *left > *right;
}

int BinarySearchOrInsertionIndex(
    const void* base, int elementSize, int count, const void* key,
    short (__cdecl *compare)(const void*, const void*))
{
    int low = 0;
    int high = count - 1;
    while (low <= high)
    {
        const int middle = (low + high) >> 1;
        const void* element = static_cast<const unsigned char*>(base) + middle * elementSize;
        const short comparison = compare(key, element);
        if (comparison < 0)
            high = middle - 1;
        else if (comparison == 0)
            return middle;
        else
            low = middle + 1;
    }
    return low;
}

int BinarySearchIndicesOrInsertionIndex(
    int count, unsigned int key, short (__cdecl *compare)(int, unsigned int, unsigned int), unsigned int context)
{
    int low = 0;
    int high = static_cast<int>(static_cast<unsigned int>(count) - 1u);
    while (low <= high)
    {
        const int middle = static_cast<int>(
            static_cast<unsigned int>(low) + static_cast<unsigned int>(high)) >> 1;
        const short comparison = compare(middle, key, context);
        if (comparison < 0)
            high = static_cast<int>(static_cast<unsigned int>(middle) - 1u);
        else if (comparison == 0)
            return middle;
        else
            low = static_cast<int>(static_cast<unsigned int>(middle) + 1u);
    }
    return low;
}

void BubbleSort(
    void* base, unsigned int elementSize, unsigned int count, short (*compare)(const void*, const void*))
{
    SortAdjacentElements(static_cast<unsigned char*>(base), elementSize, count, compare);
}

void QuickSort(
    void* base, unsigned int elementSize, unsigned int count, short (*compare)(const void*, const void*))
{
    unsigned char* elements = static_cast<unsigned char*>(base);
    while (count > QuickSortSmallRangeLimit)
    {
        unsigned char* left = elements;
        unsigned char* right = elements + (count - 1) * elementSize;
        unsigned char* pivot = elements + (count >> 1) * elementSize;

        while (left < right)
        {
            while (left != pivot && compare(left, pivot) <= 0)
                left += elementSize;

            while (right != pivot && compare(pivot, right) <= 0)
                right -= elementSize;

            if (left >= right)
                break;

            if (pivot == left)
                pivot = right;
            else if (pivot == right)
                pivot = left;

            ExchangeBytes(left, right, elementSize);
        }

        const unsigned int leftCount = static_cast<unsigned int>(pivot - elements) / elementSize;
        const unsigned int rightCount = count - leftCount - 1;
        if (static_cast<int>(leftCount) > static_cast<int>(rightCount))
        {
            QuickSort(pivot + elementSize, elementSize, rightCount, compare);
            count = leftCount;
        }
        else
        {
            QuickSort(elements, elementSize, leftCount, compare);
            elements = pivot + elementSize;
            count = rightCount;
        }
    }

    SortAdjacentElements(elements, elementSize, count, compare);
}
