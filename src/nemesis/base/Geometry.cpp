#include "base/Geometry.h"

#include "base/Algorithms.h"
#include "base/SortRecords.h"
#include "platform/CRuntime.h"
#include "resource/CompressedFile.h"
#include "resource/PersistStream.h"
#include "resource/XmlParser.h"

#include "stl/algorithm.h"
#include "stl/vector.h"

namespace
{
constexpr int kRectangleSubtractionPieceCount = 4;
constexpr unsigned int kLargestWordRoot = 0xffffu;
constexpr unsigned int kLargestWordRootSquared = kLargestWordRoot * kLargestWordRoot;

#pragma intrinsic(sqrt)

#pragma float_control(precise, off)

#pragma intrinsic(asin)

const int kPercentScale = 100;

enum GeometryClassification
{
    OutsideCircle = -1,
    IntersectsCircle = 0,
    InsideCircle = 1,
    PointOutsideCircle = 0,
    PointInsideCircle = 2
};

int AddWrapped(int left, int right)
{
    return static_cast<int>(static_cast<unsigned int>(left) + static_cast<unsigned int>(right));
}

int SubtractWrapped(int left, int right)
{
    return static_cast<int>(static_cast<unsigned int>(left) - static_cast<unsigned int>(right));
}

int MultiplyWrapped(int left, int right)
{
    return static_cast<int>(static_cast<unsigned int>(left) * static_cast<unsigned int>(right));
}

int AbsoluteWrapped(int value)
{
    return value < 0 ? SubtractWrapped(0, value) : value;
}

unsigned int SquaredVectorLength(int x, int y)
{
    const unsigned int horizontal = static_cast<unsigned int>(x);
    const unsigned int vertical = static_cast<unsigned int>(y);
    return horizontal * horizontal + vertical * vertical;
}

template<class VisitPoint>
static void VisitRasterLine(int x, int y, int endX, int endY, VisitPoint visitPoint)
{
    const int dx = SubtractWrapped(endX, x);
    const int dy = SubtractWrapped(endY, y);
    const int width = AbsoluteWrapped(dx);
    const int height = AbsoluteWrapped(dy);
    const bool horizontalMajor = width > height;
    const int major = horizontalMajor ? width : height;
    const int minor = horizontalMajor ? height : width;
    const int stepX = horizontalMajor ? (dx > 0 ? 1 : -1) : (dx < 0 ? -1 : 1);
    const int stepY = horizontalMajor
        ? (dy > 0 ? 1 : dy < 0 ? -1 : dx > 0 ? 1 : -1)
        : (dy > 0 ? 1 : -1);
    int error = SubtractWrapped(major, MultiplyWrapped(2, minor));

    for (;;)
    {
        if (horizontalMajor ? (stepX > 0 ? x > endX : x < endX) : (stepY > 0 ? y > endY : y < endY))
            return;
        if (visitPoint(x, y))
            return;

        if (error <= 0)
        {
            if (horizontalMajor)
                y = AddWrapped(y, stepY);
            else
                x = AddWrapped(x, stepX);
            error = AddWrapped(error, MultiplyWrapped(2, SubtractWrapped(major, minor)));
        }
        else
        {
            error = SubtractWrapped(error, MultiplyWrapped(2, minor));
        }

        if (horizontalMajor)
            x = AddWrapped(x, stepX);
        else
            y = AddWrapped(y, stepY);
    }
}

bool WithinSegmentParameter(int numerator, int denominator)
{
    return denominator > 0 ? numerator >= 0 && numerator <= denominator
                           : numerator >= denominator && numerator <= 0;
}

enum CircleRectangleRelation
{
    CircleDisjoint = 0,
    CircleOverlapping = 1,
    CircleContaining = 2
};

int SquaredCoordinateLength(int x, int y)
{
    return static_cast<int>(static_cast<unsigned int>(x) * static_cast<unsigned int>(x)
        + static_cast<unsigned int>(y) * static_cast<unsigned int>(y));
}

const unsigned int kCoordinateShiftMask = 31;
}

const Rect16* SubtractRectangle(const Rect16* bounds, const Rect16* cut,
    Rect16* leftPart, Rect16* topPart, Rect16* rightPart, Rect16* bottomPart)
{
    *topPart = *bounds;
    topPart->bottom = static_cast<short>(stl::min(int(cut->top) - 1, int(bounds->bottom)));
    *bottomPart = *bounds;
    bottomPart->top = static_cast<short>(stl::max(int(cut->bottom) + 1, int(bounds->top)));

    const short overlapTop = stl::max(cut->top, bounds->top);
    leftPart->top = overlapTop;
    rightPart->top = overlapTop;
    const short overlapBottom = stl::min(bounds->bottom, cut->bottom);
    leftPart->bottom = overlapBottom;
    rightPart->bottom = overlapBottom;

    leftPart->left = bounds->left;
    leftPart->right = static_cast<short>(stl::min(int(cut->left) - 1, int(bounds->right)));
    rightPart->left = static_cast<short>(stl::max(int(cut->right) + 1, int(bounds->left)));
    rightPart->right = bounds->right;
    return bounds;
}

int IsRectangleContained(const Rect16* inner, const Rect16* outer)
{
    return outer->left <= inner->left && inner->right <= outer->right &&
        outer->top <= inner->top && inner->bottom <= outer->bottom;
}

int TranslateRectangleIntoBounds(Rect16* rect, const Rect16* bounds)
{
    bool unchanged = true;
    if (rect->left < bounds->left)
    {
        rect->right = static_cast<short>(rect->right + bounds->left - rect->left);
        rect->left = bounds->left;
        unchanged = false;
    }
    if (rect->right > bounds->right)
    {
        rect->left = static_cast<short>(rect->left + bounds->right - rect->right);
        rect->right = bounds->right;
        unchanged = false;
    }
    if (rect->top < bounds->top)
    {
        rect->bottom = static_cast<short>(rect->bottom + bounds->top - rect->top);
        rect->top = bounds->top;
        unchanged = false;
    }
    if (rect->bottom > bounds->bottom)
    {
        rect->top = static_cast<short>(rect->top + bounds->bottom - rect->bottom);
        rect->bottom = bounds->bottom;
        unchanged = false;
    }
    return unchanged;
}

void ClipRectangles(Rect16* rectangles, short* count, const Rect16* clip)
{
    short kept = 0;
    for (short index = 0; index < *count; ++index)
    {
        Rect16& rect = rectangles[index];
        rect.left = stl::max(rect.left, clip->left);
        rect.top = stl::max(rect.top, clip->top);
        rect.right = stl::min(rect.right, clip->right);
        rect.bottom = stl::min(rect.bottom, clip->bottom);
        if (rect.left <= rect.right && rect.top <= rect.bottom)
        {
            if (kept < index)
                rectangles[kept] = rect;
            ++kept;
        }
    }
    *count = kept;
}

const char* AddRectanglesToRegion(Rect16* buffer, short* size, int capacity, const Rect16* source, int count)
{
    for (; static_cast<short>(count) != 0; --count)
    {
        if (*size >= static_cast<short>(capacity))
            return g_pathTooLongError;
        buffer[*size] = *source;
        const unsigned short offset = static_cast<unsigned short>(*size);
        ++source;
        short added = 1;
        const char* error = SubtractRectangles(buffer + static_cast<short>(offset), &added,
            static_cast<short>(capacity - offset), buffer, static_cast<short>(offset));
        if (error)
            return error;
        *size = static_cast<short>(*size + added);
    }
    return nullptr;
}

__declspec(noinline) const char* SubtractRectangles(Rect16* buffer, short* count, short capacity,
    const Rect16* clips, short clipCount)
{
    if (clipCount == 0)
        return nullptr;
    do
    {
        --clipCount;
        int sourceIndex = int(capacity) - *count;
        memmove(buffer + sourceIndex, buffer, *count * sizeof(Rect16));
        *count = 0;
        for (; sourceIndex < capacity; ++sourceIndex)
        {
            if (*count + kRectangleSubtractionPieceCount >= sourceIndex)
                return nullptr;
            const Rect16& source = buffer[sourceIndex];
            const Rect16& clip = clips[clipCount];
            if (source.left > clip.right || source.right < clip.left ||
                source.top > clip.bottom || source.bottom < clip.top)
            {
                buffer[*count] = source;
                ++*count;
                continue;
            }

            Rect16 pieces[kRectangleSubtractionPieceCount];
            SubtractRectangle(&source, &clip, &pieces[0], &pieces[1], &pieces[2], &pieces[3]);
            for (const Rect16& piece : pieces)
            {
                if (piece.left > piece.right || piece.top > piece.bottom)
                    continue;
                if (*count >= sourceIndex)
                    return g_pathTooLongError;
                buffer[*count] = piece;
                ++*count;
            }
        }
    } while (clipCount != 0);
    return nullptr;
}

int SubtractSecondWordsWithLeftPointerPrefix(const void* left, const void* right)
{
    // VC6 loaded the left word into AX while EAX still held the left pointer, so the
    // pointer's upper half stays in the result.
    const unsigned int leftHighHalf = reinterpret_cast<unsigned int>(left) & 0xFFFF0000u;
    const unsigned short leftWord = static_cast<const unsigned short*>(left)[1];
    const unsigned short rightWord = static_cast<const unsigned short*>(right)[1];
    return static_cast<int>((leftHighHalf | leftWord) - rightWord);
}

int SubtractFirstWordsWithLeftPointerPrefix(const void* left, const void* right)
{
    // VC6 loaded the left word into AX while EAX still held the left pointer, so the
    // pointer's upper half stays in the result.
    const unsigned int leftHighHalf = reinterpret_cast<unsigned int>(left) & 0xFFFF0000u;
    const unsigned short leftWord = *static_cast<const unsigned short*>(left);
    const unsigned short rightWord = *static_cast<const unsigned short*>(right);
    return static_cast<int>((leftHighHalf | leftWord) - rightWord);
}

const char* NormalizeRectangleUnion(Rect16* rectangles, short remaining, Rect16* output, short* outputCount)
{
    QuickSort(rectangles, sizeof(Rect16), remaining, SubtractSecondWordsWithLeftPointerPrefix);
    const short capacity = *outputCount;
    *outputCount = 0;
    short activeCount = 0;
    short previousCount = 0;
    short bandTop = rectangles[0].top;

    for (;;)
    {
        short bandBottom;
        if (remaining == 0)
        {
            if (activeCount == 0)
                return nullptr;
            bandBottom = rectangles[0].bottom;
        }
        else
            bandBottom = static_cast<short>(rectangles[activeCount].top - 1);

        for (short index = 0; index < activeCount; ++index)
            bandBottom = stl::min(bandBottom, rectangles[index].bottom);

        if (activeCount != 0)
        {
            BubbleSort(rectangles, sizeof(Rect16), activeCount, SubtractFirstWordsWithLeftPointerPrefix);
            short previousIndex = 0;
            short runCount = 0;
            short index = 0;
            while (index < activeCount)
            {
                const short left = rectangles[index].left;
                short right = rectangles[index].right;
                ++index;
                while (index < activeCount && int(rectangles[index].left) <= int(right) + 1)
                {
                    right = stl::max(right, rectangles[index].right);
                    ++index;
                }

                while (previousIndex < previousCount && left < output[previousIndex].left)
                    ++previousIndex;

                if (previousIndex < previousCount && left == output[previousIndex].left &&
                    right == output[previousIndex].right)
                {
                    --previousCount;
                    output[previousIndex].bottom = bandBottom;
                    if (previousIndex < previousCount)
                        stl::swap(output[previousIndex], output[previousCount]);
                }
                else
                {
                    if (*outputCount >= capacity)
                        return g_pathTooLongError;
                    ++*outputCount;
                    Rect16& span = output[int(previousCount) + runCount];
                    span.left = left;
                    span.top = bandTop;
                    span.right = right;
                    span.bottom = bandBottom;
                }
                ++runCount;
            }
            output += previousCount;
            previousCount = runCount;
        }

        if (remaining != 0)
        {
            do
            {
                if (int(rectangles[activeCount].top) - 1 != int(bandBottom))
                    break;
                --remaining;
                ++activeCount;
            } while (remaining != 0);
        }

        for (short index = 0; index < activeCount; ++index)
        {
            if (rectangles[index].bottom <= bandBottom)
            {
                rectangles[index] = rectangles[0];
                --index;
                ++rectangles;
                --activeCount;
            }
        }
        bandTop = static_cast<short>(bandBottom + 1);
        if (activeCount == 0)
        {
            output += previousCount;
            previousCount = 0;
        }
    }
}

int MultiplyDivide(int multiplicand, int multiplier, int divisor)
{
    return static_cast<int>((static_cast<long long>(multiplicand) * multiplier) / divisor);
}

Point32* ScaleDirectionToLength(Point32* result, int x, int y, int length)
{
    const unsigned int unsignedX = static_cast<unsigned int>(x);
    const unsigned int unsignedY = static_cast<unsigned int>(y);
    const int magnitude = static_cast<int>(IntegerSquareRoot(unsignedY * unsignedY + unsignedX * unsignedX));
    if (magnitude == 0)
    {
        result->x = 0;
        result->y = length;
        return result;
    }
    const int scaledX = static_cast<int>(unsignedX * static_cast<unsigned int>(length));
    const int scaledY = static_cast<int>(unsignedY * static_cast<unsigned int>(length));
    result->x = scaledX / magnitude;
    result->y = scaledY / magnitude;
    return result;
}

int Circle::ClassifyPoint(const Point32* point)
{
    const int squaredDistance = static_cast<int>(
        SquaredVectorLength(SubtractWrapped(point->x, center.x), SubtractWrapped(point->y, center.y)));
    return squaredDistance > radiusSquared ? PointOutsideCircle : PointInsideCircle;
}

int Circle::ClassifyRectangle(const Rect32* rectangle)
{
    if (SubtractWrapped(center.x, radius) > rectangle->right
        || AddWrapped(center.x, radius) < rectangle->left
        || SubtractWrapped(center.y, radius) > rectangle->bottom
        || AddWrapped(center.y, radius) < rectangle->top)
    {
        return CircleDisjoint;
    }

    int nearX = AbsoluteWrapped(SubtractWrapped(center.x, rectangle->left));
    int farX = AbsoluteWrapped(SubtractWrapped(center.x, rectangle->right));
    int nearY = AbsoluteWrapped(SubtractWrapped(center.y, rectangle->top));
    int farY = AbsoluteWrapped(SubtractWrapped(center.y, rectangle->bottom));
    if (nearX > farX)
    {
        stl::swap(nearX, farX);
    }
    if (nearY > farY)
    {
        stl::swap(nearY, farY);
    }
    if (SquaredCoordinateLength(farX, farY) <= radiusSquared)
    {
        return CircleContaining;
    }
    if (SquaredCoordinateLength(nearX, nearY) <= radiusSquared)
    {
        return CircleOverlapping;
    }
    if (center.x >= SubtractWrapped(rectangle->left, radius)
        && center.x <= AddWrapped(rectangle->right, radius)
        && center.y >= rectangle->top && center.y <= rectangle->bottom)
    {
        return CircleOverlapping;
    }
    if (center.x >= rectangle->left && center.x <= rectangle->right
        && center.y >= SubtractWrapped(rectangle->top, radius)
        && center.y <= AddWrapped(rectangle->bottom, radius))
    {
        return CircleOverlapping;
    }
    return CircleDisjoint;
}

Point32* Point32::Multiply(Point32* result, int scale)
{
    const int scaledY = static_cast<int>(static_cast<unsigned int>(y) * static_cast<unsigned int>(scale));
    const int scaledX = static_cast<int>(static_cast<unsigned int>(x) * static_cast<unsigned int>(scale));
    result->x = scaledX;
    result->y = scaledY;
    return result;
}

Point32* Point32::Divide(Point32* result, int divisor)
{
    const int dividedY = y / divisor;
    const int dividedX = x / divisor;
    result->y = dividedY;
    result->x = dividedX;
    return result;
}

Rect16* Rect16::Set(short newLeft, short newTop, short newRight, short newBottom)
{
    left = newLeft;
    top = newTop;
    right = newRight;
    bottom = newBottom;
    return this;
}

Point16* Point16::CopyTo(Point16* destination)
{
    const short copiedY = y;
    const short copiedX = x;
    destination->x = copiedX;
    destination->y = copiedY;
    return destination;
}

Point32* Rect32::GetCenter(Point32* center)
{
    const int sumY = AddWrapped(top, bottom);
    const int sumX = AddWrapped(left, right);
    center->y = sumY / 2;
    center->x = sumX / 2;
    return center;
}

Rect32* Rect32::Offset(int dx, int dy)
{
    left = AddWrapped(left, dx);
    top = AddWrapped(top, dy);
    right = AddWrapped(right, dx);
    bottom = AddWrapped(bottom, dy);
    return this;
}

Point32* Point32::Add(Point32* result, const Point32* other)
{
    const int sumY = AddWrapped(other->y, y);
    const int sumX = AddWrapped(other->x, x);
    result->x = sumX;
    result->y = sumY;
    return result;
}

int Point32::IsInside(const Rect32* bounds)
{
    if (x < bounds->left || x > bounds->right || y < bounds->top || y > bounds->bottom)
    {
        return 0;
    }
    return 1;
}

Rect32* Rect32::Assign(const Rect16* source)
{
    left = source->left;
    top = source->top;
    right = source->right;
    bottom = source->bottom;
    return this;
}

Point32* Point32::Assign(const Point16* source)
{
    x = source->x;
    y = source->y;
    return this;
}

int Rect32::Intersects(const Rect32* other)
{
    return left <= other->right && right >= other->left &&
           top <= other->bottom && bottom >= other->top;
}

int Rect32::IsContainedIn(const Rect32* outer)
{
    return outer->left <= left && outer->right >= right &&
           outer->top <= top && outer->bottom >= bottom;
}

Point16* Point16::Subtract(Point16* result, const Point16* other)
{
    const short differenceY = static_cast<short>(y - other->y);
    const short differenceX = static_cast<short>(x - other->x);
    result->x = differenceX;
    result->y = differenceY;
    return result;
}

Rect32* Rect32::Intersect(const Rect32* other)
{
    if (other->left > left)
    {
        left = other->left;
    }
    if (other->top > top)
    {
        top = other->top;
    }
    if (other->right < right)
    {
        right = other->right;
    }
    if (other->bottom < bottom)
    {
        bottom = other->bottom;
    }
    return this;
}

Rect32 Rect32::SubtractOffset(const Point32* offset)
{
    return Rect32(left - offset->x, top - offset->y, right - offset->x, bottom - offset->y);
}

Point32* Rect32::GetBottomRight(Point32* output)
{
    const int cornerY = bottom;
    const int cornerX = right;
    output->x = cornerX;
    output->y = cornerY;
    return output;
}

int Point32::ClampToRect(const Rect32* bounds)
{
    bool unchanged = true;
    if (x < bounds->left)
    {
        x = bounds->left;
        unchanged = false;
    }
    if (x > bounds->right)
    {
        x = bounds->right;
        unchanged = false;
    }
    if (y < bounds->top)
    {
        y = bounds->top;
        unchanged = false;
    }
    if (y > bounds->bottom)
    {
        y = bounds->bottom;
        unchanged = false;
    }
    return unchanged;
}

Rect32* Rect32::Inflate(int leftAmount, int topAmount, int rightAmount, int bottomAmount)
{
    left = SubtractWrapped(left, leftAmount);
    top = SubtractWrapped(top, topAmount);
    right = AddWrapped(right, rightAmount);
    bottom = AddWrapped(bottom, bottomAmount);
    return this;
}

int Rect32::IsEmpty()
{
    return left > right || top > bottom;
}

unsigned int IntegerSquareRoot(unsigned int value)
{
    unsigned int estimate;
    if (value < 0x10000u)
    {
        if (value < 0x100u)
            return g_integerSquareRootTable[value] >> 4;
        if (value < 0x1000u)
        {
            if (value < 0x400u)
                estimate = g_integerSquareRootTable[value >> 2] >> 3;
            else
                estimate = g_integerSquareRootTable[value >> 4] >> 2;
        }
        else if (value < 0x4000u)
            estimate = g_integerSquareRootTable[value >> 6] >> 1;
        else
            estimate = g_integerSquareRootTable[value >> 8];
        ++estimate;
    }
    else if (value < 0x1000000u)
    {
        if (value < 0x100000u)
        {
            if (value < 0x40000u)
                estimate = static_cast<unsigned int>(g_integerSquareRootTable[value >> 10]) << 1;
            else
                estimate = static_cast<unsigned int>(g_integerSquareRootTable[value >> 12]) << 2;
        }
        else if (value < 0x400000u)
            estimate = static_cast<unsigned int>(g_integerSquareRootTable[value >> 14]) << 3;
        else
            estimate = static_cast<unsigned int>(g_integerSquareRootTable[value >> 16]) << 4;
        estimate = (value / estimate + estimate + 1u) >> 1;
    }
    else
    {
        if (value < 0x10000000u)
        {
            if (value < 0x4000000u)
                estimate = static_cast<unsigned int>(g_integerSquareRootTable[value >> 18]) << 5;
            else
                estimate = static_cast<unsigned int>(g_integerSquareRootTable[value >> 20]) << 6;
        }
        else if (value < 0x40000000u)
            estimate = static_cast<unsigned int>(g_integerSquareRootTable[value >> 22]) << 7;
        else
        {
            if (value >= kLargestWordRootSquared)
                return kLargestWordRoot;
            estimate = static_cast<unsigned int>(g_integerSquareRootTable[value >> 24]) << 8;
        }
        estimate = (value / estimate + estimate + 1u) >> 1;
        estimate = (value / estimate + estimate + 1u) >> 1;
    }
    if (estimate * estimate > value)
        --estimate;
    return estimate;
}

int PackedWord::IsNotEqual(const PackedWord* other)
{
    return value != other->value;
}

double CalculateEuclideanDistance(int x1, int y1, int x2, int y2)
{
    const int squaredDistance = static_cast<int>(
        SquaredVectorLength(SubtractWrapped(x1, x2), SubtractWrapped(y1, y2)));
    return sqrt(static_cast<double>(squaredDistance));
}

Point32* Point32::ShiftLeft(Point32* result, unsigned int shift)
{
    const unsigned int sourceY = static_cast<unsigned int>(y);
    const unsigned int sourceX = static_cast<unsigned int>(x);
    shift &= kCoordinateShiftMask;
    result->x = static_cast<int>(sourceX << shift);
    result->y = static_cast<int>(sourceY << shift);
    return result;
}

Point32* Point32::ShiftRight(Point32* result, unsigned int shift)
{
    const int sourceY = y;
    const int sourceX = x;
    shift &= kCoordinateShiftMask;
    result->x = sourceX >> shift;
    result->y = sourceY >> shift;
    return result;
}

void AppendLinePoints(int x, int y, int endX, int endY, stl::vector<IntPair>** output)
{
    VisitRasterLine(x, y, endX, endY, [output](int pointX, int pointY)
    {
        const IntPair point = {pointX, pointY};
        (*output)->push_back(point);
        return false;
    });
}

Point32* Point32::Subtract(Point32* result, const Point32* other)
{
    const unsigned int differenceY = static_cast<unsigned int>(y) - static_cast<unsigned int>(other->y);
    const unsigned int differenceX = static_cast<unsigned int>(x) - static_cast<unsigned int>(other->x);
    result->x = static_cast<int>(differenceX);
    result->y = static_cast<int>(differenceY);
    return result;
}

int CalculateSquaredDistance(int x1, int y1, int x2, int y2)
{
    return static_cast<int>(SquaredVectorLength(SubtractWrapped(x1, x2), SubtractWrapped(y1, y2)));
}

bool IntersectLineSegments(int x1, int y1, int x2, int y2,
    int x3, int y3, int x4, int y4, Point32* intersection)
{
    const int firstDeltaX = SubtractWrapped(x1, x2);
    const int firstDeltaY = SubtractWrapped(y1, y2);
    const int secondDeltaX = SubtractWrapped(x3, x4);
    const int secondReversedDeltaY = SubtractWrapped(y4, y3);
    const int determinant = AddWrapped(MultiplyWrapped(secondDeltaX, firstDeltaY), MultiplyWrapped(firstDeltaX, secondReversedDeltaY));

    if (determinant == 0)
    {
        if (firstDeltaX == 0 && x3 == x1)
        {
            const int low = stl::min(y1, y2);
            const int high = stl::max(y1, y2);
            if (low <= y3 && y3 <= high)
            {
                intersection->x = x3;
                intersection->y = y3;
                return true;
            }
            if (low <= y4 && y4 <= high)
            {
                intersection->x = x4;
                intersection->y = y4;
                return true;
            }
        }
        else if (firstDeltaY == 0 && y3 == y1)
        {
            const int low = stl::min(x1, x2);
            const int high = stl::max(x1, x2);
            if (low <= x3 && x3 <= high)
            {
                intersection->x = x3;
                intersection->y = y3;
                return true;
            }
            if (low <= x4 && x4 <= high)
            {
                intersection->x = x4;
                intersection->y = y4;
                return true;
            }
        }
        else
        {
            if (MultiplyWrapped(SubtractWrapped(y4, y2), firstDeltaX)
                == MultiplyWrapped(SubtractWrapped(x4, x2), firstDeltaY))
                return true;
            if (MultiplyWrapped(SubtractWrapped(y3, y2), firstDeltaX)
                == MultiplyWrapped(SubtractWrapped(x3, x2), firstDeltaY))
                return true;
        }
        return false;
    }

    const int firstSegmentNumerator = AddWrapped(MultiplyWrapped(SubtractWrapped(y4, y2), secondDeltaX),
        MultiplyWrapped(SubtractWrapped(x4, x2), secondReversedDeltaY));
    if (!WithinSegmentParameter(firstSegmentNumerator, determinant))
        return false;

    const int secondSegmentNumerator = AddWrapped(
        MultiplyWrapped(SubtractWrapped(y2, y1), SubtractWrapped(x4, x2)),
        MultiplyWrapped(SubtractWrapped(y4, y2), firstDeltaX));
    if (!WithinSegmentParameter(secondSegmentNumerator, determinant))
        return false;

    intersection->x = AddWrapped(MultiplyWrapped(secondDeltaX, secondSegmentNumerator) / determinant, x4);
    intersection->y = AddWrapped(MultiplyWrapped(SubtractWrapped(y3, y4), secondSegmentNumerator) / determinant, y4);
    return true;
}

LineRectangleHit::LineRectangleHit(int left, int top, int right, int bottom)
{
    bounds.left = left;
    bounds.top = top;
    bounds.right = right;
    found = 0;
    bounds.bottom = bottom;
}

Point32* LineRectangleHit::GetHitPoint(Point32* result)
{
    result->x = hitPoint.x;
    result->y = hitPoint.y;
    return result;
}

void FindFirstLineRectangleHit(int x, int y, int endX, int endY, LineRectangleHit* hit)
{
    VisitRasterLine(x, y, endX, endY, [hit](int pointX, int pointY)
    {
        if (pointX < hit->bounds.left || pointX > hit->bounds.right
            || pointY < hit->bounds.top || pointY > hit->bounds.bottom)
            return false;

        hit->hitPoint.x = pointX;
        hit->hitPoint.y = pointY;
        hit->found = 1;
        return true;
    });
}

Rect32* Circle::GetBoundingRectangle(Rect32* bounds)
{
    const int horizontalCenter = center.x;
    const int verticalCenter = center.y;
    const int extent = radius;
    bounds->right = AddWrapped(horizontalCenter, extent);
    bounds->bottom = AddWrapped(verticalCenter, extent);
    bounds->left = SubtractWrapped(horizontalCenter, extent);
    bounds->top = SubtractWrapped(verticalCenter, extent);
    return bounds;
}

int Point32::IsNotEqual(const Point32* other)
{
    return x != other->x || y != other->y;
}

Circle* Circle::Initialize(const Point32* position, unsigned int radius)
{
    center.x = position->x;
    center.y = position->y;
    this->radius = static_cast<int>(radius);
    radiusSquared = static_cast<int>(radius * radius);
    return this;
}

int GetVectorAngleDegrees(int x, int y)
{
    const double length = sqrt(static_cast<double>(static_cast<int>(SquaredVectorLength(x, y))));
    if (!(length >= kVectorNearZeroTolerance))
        return 0;

    double angle = asin(static_cast<double>(AbsoluteWrapped(y)) / length);
    if (x >= 0)
    {
        if (y < 0)
            angle = kVectorAngleFullTurnRadians - angle;
    }
    else
    {
        if (y >= 0)
            angle = -angle;
        angle += kVectorAngleHalfTurnRadians;
    }
    return static_cast<int>(angle * kVectorAngleDegreesPerRadian);
}

unsigned int GetVectorLength(int x, int y)
{
    return IntegerSquareRoot(SquaredVectorLength(x, y));
}

int GetVectorCosinePercent(int x1, int y1, int x2, int y2)
{
    const unsigned int secondLength = IntegerSquareRoot(SquaredVectorLength(x2, y2));
    const unsigned int firstLength = IntegerSquareRoot(SquaredVectorLength(x1, y1));
    int denominator = static_cast<int>(firstLength * secondLength);
    if (denominator == 0)
        denominator = 1;

    const int numerator = MultiplyWrapped(
        AddWrapped(MultiplyWrapped(y2, y1), MultiplyWrapped(x1, x2)), kPercentScale);
    return numerator / denominator;
}

int ClampInt(int value, int lowerBound, int upperBound)
{
    if (value < lowerBound)
        return lowerBound;
    if (value > upperBound)
        return upperBound;
    return value;
}

unsigned int Point32::DistanceTo(int targetX, int targetY)
{
    const unsigned int deltaX = static_cast<unsigned int>(targetX) - static_cast<unsigned int>(x);
    const unsigned int deltaY = static_cast<unsigned int>(targetY) - static_cast<unsigned int>(y);
    return IntegerSquareRoot(deltaX * deltaX + deltaY * deltaY);
}

int Point16::IsLessLexicographically(const Point16* other)
{
    if (x < other->x || (x == other->x && y < other->y))
    {
        return 1;
    }
    return 0;
}

short ClassifyRectangleCircleIntersection(const Rect32* rectangle, int centerX, int centerY, int radius)
{
    if (SubtractWrapped(centerX, radius) > rectangle->right
        || AddWrapped(centerX, radius) < rectangle->left
        || SubtractWrapped(centerY, radius) > rectangle->bottom
        || AddWrapped(centerY, radius) < rectangle->top)
        return OutsideCircle;

    int nearX = AbsoluteWrapped(SubtractWrapped(centerX, rectangle->left));
    int farX = AbsoluteWrapped(SubtractWrapped(centerX, rectangle->right));
    int nearY = AbsoluteWrapped(SubtractWrapped(centerY, rectangle->top));
    int farY = AbsoluteWrapped(SubtractWrapped(centerY, rectangle->bottom));
    if (nearX > farX)
        stl::swap(nearX, farX);
    if (nearY > farY)
        stl::swap(nearY, farY);

    const int radiusSquared = MultiplyWrapped(radius, radius);
    if (static_cast<int>(SquaredVectorLength(farX, farY)) <= radiusSquared)
        return InsideCircle;
    if (static_cast<int>(SquaredVectorLength(nearX, nearY)) <= radiusSquared)
        return IntersectsCircle;

    if (centerX >= SubtractWrapped(rectangle->left, radius)
        && centerX <= AddWrapped(rectangle->right, radius)
        && centerY >= rectangle->top && centerY <= rectangle->bottom)
        return IntersectsCircle;

    if (centerX >= rectangle->left && centerX <= rectangle->right
        && centerY >= SubtractWrapped(rectangle->top, radius)
        && centerY <= AddWrapped(rectangle->bottom, radius))
        return IntersectsCircle;

    return OutsideCircle;
}

void Point16::AssignFromPoint32(const Point32* position)
{
    x = static_cast<short>(position->x);
    y = static_cast<short>(position->y);
}

Rect32* Rect32::AddOffset(Rect32* result, const Point32* offset)
{
    const int translatedTop = AddWrapped(top, offset->y);
    const int translatedBottom = AddWrapped(bottom, offset->y);
    const int translatedRight = AddWrapped(right, offset->x);
    const int translatedLeft = AddWrapped(left, offset->x);

    result->right = translatedRight;
    result->bottom = translatedBottom;
    result->top = translatedTop;
    result->left = translatedLeft;
    return result;
}

void Circle::Persist(CVXPersistStream* archive)
{
    XmlTagScope scope(archive, "CircleArea");
    archive->SerializeLong(&center.x, "x");
    archive->SerializeLong(&center.y, "y");
    archive->SerializeLong(&radius, "radius");
    if (archive->loading == 1)
    {
        const unsigned int extent = static_cast<unsigned int>(radius);
        radiusSquared = static_cast<int>(extent * extent);
    }
}

int Rect32::Equals(const Rect32* other)
{
    return left == other->left && top == other->top && right == other->right && bottom == other->bottom;
}

Point32* Point32::Offset(const Point32* offset)
{
    x = static_cast<int>(static_cast<unsigned int>(x) + static_cast<unsigned int>(offset->x));
    y = static_cast<int>(static_cast<unsigned int>(y) + static_cast<unsigned int>(offset->y));
    return this;
}

Rect32* Rect32::SetPositionAndSize(int x, int y, int width, int height)
{
    left = x;
    right = SubtractWrapped(AddWrapped(x, width), 1);
    top = y;
    bottom = SubtractWrapped(AddWrapped(y, height), 1);
    return this;
}

Rect16* Rect16::CenterOnPoint(const Point32* center)
{
    const short oldLeft = left;
    const short oldBottom = bottom;
    const short oldRight = right;
    const short oldTop = top;
    const short deltaY = static_cast<short>(static_cast<short>(center->y) - (int(oldTop) + oldBottom) / 2);
    const short deltaX = static_cast<short>(static_cast<short>(center->x) - (int(oldLeft) + oldRight) / 2);
    bottom = static_cast<short>(oldBottom + deltaY);
    right = static_cast<short>(oldRight + deltaX);
    top = static_cast<short>(oldTop + deltaY);
    left = static_cast<short>(oldLeft + deltaX);
    return this;
}

void Rect16::Translate(short deltaX, short deltaY)
{
    left = static_cast<short>(left + deltaX);
    top = static_cast<short>(top + deltaY);
    right = static_cast<short>(right + deltaX);
    bottom = static_cast<short>(bottom + deltaY);
}

Point16* Rect16::GetCenter(Point16* center)
{
    const int centerY = (int(top) + bottom) / 2;
    const int centerX = (int(left) + right) / 2;
    center->y = static_cast<short>(centerY);
    center->x = static_cast<short>(centerX);
    return center;
}

Rect16* Rect16::CenterOnPoint16(const Point16* center)
{
    const short oldLeft = left;
    const short oldTop = top;
    const short oldRight = right;
    const short oldBottom = bottom;
    const short deltaY = static_cast<short>(center->y - (int(oldTop) + oldBottom) / 2);
    const short deltaX = static_cast<short>(center->x - (int(oldLeft) + oldRight) / 2);
    bottom = static_cast<short>(oldBottom + deltaY);
    right = static_cast<short>(oldRight + deltaX);
    top = static_cast<short>(oldTop + deltaY);
    left = static_cast<short>(oldLeft + deltaX);
    return this;
}

Rect32* Rect32::MoveCenterTo(const Point32* center)
{
    const int centerX = AddWrapped(left, right) / 2;
    const int centerY = AddWrapped(top, bottom) / 2;
    const int dy = SubtractWrapped(center->y, centerY);
    const int dx = SubtractWrapped(center->x, centerX);

    right = AddWrapped(right, dx);
    top = AddWrapped(top, dy);
    bottom = AddWrapped(bottom, dy);
    left = AddWrapped(left, dx);
    return this;
}

void Rect32::UnionWith(const Rect32* other)
{
    if (other->left > other->right || other->top > other->bottom)
    {
        return;
    }

    if (left > right || top > bottom)
    {
        *this = *other;
        return;
    }

    if (other->left < left)
    {
        left = other->left;
    }
    if (other->top < top)
    {
        top = other->top;
    }
    if (other->right > right)
    {
        right = other->right;
    }
    if (other->bottom > bottom)
    {
        bottom = other->bottom;
    }
}

bool Rect16::ConstrainToBounds(const Rect16* bounds)
{
    bool unchanged = true;
    if (left < bounds->left)
    {
        right = static_cast<short>(right + (bounds->left - left));
        left = bounds->left;
        unchanged = false;
    }
    if (right > bounds->right)
    {
        left = static_cast<short>(left + (bounds->right - right));
        right = bounds->right;
        unchanged = false;
    }
    if (top < bounds->top)
    {
        bottom = static_cast<short>(bottom + (bounds->top - top));
        top = bounds->top;
        unchanged = false;
    }
    if (bottom > bounds->bottom)
    {
        top = static_cast<short>(top + (bounds->bottom - bottom));
        bottom = bounds->bottom;
        unchanged = false;
    }
    return unchanged;
}

Rect16* Rect16::CenterIn(const Rect16* target)
{
    const int targetCenterX = (int(target->left) + int(target->right)) / 2;
    const int targetCenterY = (int(target->top) + int(target->bottom)) / 2;
    const int deltaX = targetCenterX - (int(left) + int(right)) / 2;
    const int deltaY = targetCenterY - (int(top) + int(bottom)) / 2;

    left = static_cast<short>(left + deltaX);
    right = static_cast<short>(right + deltaX);
    top = static_cast<short>(top + deltaY);
    bottom = static_cast<short>(bottom + deltaY);
    return this;
}

int Rect16::IsEmpty()
{
    return left > right || top > bottom;
}

Point32* OffsetPointAwayFromPoint(Point32* result, int x, int y, int otherX, int otherY, int distance)
{
    int dx = SubtractWrapped(x, otherX);
    int dy = SubtractWrapped(y, otherY);
    const unsigned int length = IntegerSquareRoot(SquaredVectorLength(dx, dy));
    if (length != 0)
    {
        dx = MultiplyWrapped(dx, distance) / static_cast<int>(length);
        dy = MultiplyWrapped(dy, distance) / static_cast<int>(length);
    }
    result->x = AddWrapped(x, dx);
    result->y = AddWrapped(y, dy);
    return result;
}

unsigned int Point16::DistanceTo(Point16 point) const
{
    const unsigned int differenceX = static_cast<unsigned int>(static_cast<int>(point.x) - x);
    const unsigned int differenceY = static_cast<unsigned int>(static_cast<int>(point.y) - y);
    return IntegerSquareRoot(differenceX * differenceX + differenceY * differenceY);
}

unsigned int ComputeVectorLength(int x, int y)
{
    return IntegerSquareRoot(SquaredVectorLength(x, y));
}

Rect16* Rect16::Intersect(const Rect16* other)
{
    if (other->left > left)
    {
        left = other->left;
    }
    if (other->top > top)
    {
        top = other->top;
    }
    if (other->right < right)
    {
        right = other->right;
    }
    if (other->bottom < bottom)
    {
        bottom = other->bottom;
    }
    return this;
}

int Rect16_ContainsPoint(const Rect16* rect, const Point16* point)
{
    return rect->left <= point->x && point->x <= rect->right
        && rect->top <= point->y && point->y <= rect->bottom;
}

Rect16* Rect16::AssignStridedWords(const Rect32* source)
{
    left = static_cast<short>(source->left);
    top = static_cast<short>(source->top);
    right = static_cast<short>(source->right);
    bottom = static_cast<short>(source->bottom);
    return this;
}
