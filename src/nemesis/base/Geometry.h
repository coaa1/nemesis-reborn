#pragma once
#include "stl/vector.h"

class CVXPersistStream;
struct IntPair;
class LineRectangleHit;
class Point16;
class Point32;
class Rect16;
class Rect32;

#pragma pack(push, 2)
// Pair of signed sixteen-bit coordinates, also used for dimensions.
class Point16
{
public:
    Point16* CopyTo(Point16* destination);
    Point16* Subtract(Point16* result, const Point16* other);
    int IsLessLexicographically(const Point16* other);
    void AssignFromPoint32(const Point32* position);
    unsigned int DistanceTo(Point16 point) const;
    bool operator<(const Point16& other) const
    {
        return x < other.x || (x == other.x && y < other.y);
    }
    Point16()
    {
    }
    Point16(short x, short y) : x(x), y(y)
    {
    }

    short x;
    short y;
};

// Rectangle with signed sixteen-bit coordinates and inclusive edges.
class Rect16
{
public:
    Rect16* Set(short left, short top, short right, short bottom);
    Rect16* CenterOnPoint(const Point32* center);
    void Translate(short deltaX, short deltaY);
    Point16* GetCenter(Point16* center);
    Rect16* CenterOnPoint16(const Point16* center);
    bool ConstrainToBounds(const Rect16* bounds);
    Rect16* CenterIn(const Rect16* target);
    int IsEmpty();
    Rect16* Intersect(const Rect16* other);
    Rect16* AssignStridedWords(const Rect32* source);
    short& operator[](unsigned int index)
    {
        switch (index)
        {
        case 0: return left;
        case 1: return top;
        case 2: return right;
        default: return bottom;
        }
    }
    const short& operator[](unsigned int index) const
    {
        switch (index)
        {
        case 0: return left;
        case 1: return top;
        case 2: return right;
        default: return bottom;
        }
    }
    ~Rect16()
    {
    }
    void ExpandToInclude(const Rect16* other)
    {
        if (other->left > other->right || other->top > other->bottom)
        {
            return;
        }
        if (IsEmpty())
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

    short left;
    short top;
    short right;
    short bottom;
};

// Rectangle containing signed thirty-two-bit left, top, right, and bottom boundaries.
class Rect32
{
public:
    Point32* GetCenter(Point32* center);
    Rect32* Offset(int dx, int dy);
    Rect32* Assign(const Rect16* source);
    int Intersects(const Rect32* other);
    int IsContainedIn(const Rect32* outer);
    Rect32* Intersect(const Rect32* other);
    Rect32 SubtractOffset(const Point32* offset);
    Point32* GetBottomRight(Point32* output);
    Rect32* Inflate(int leftAmount, int topAmount, int rightAmount, int bottomAmount);
    int IsEmpty();
    Rect32* AddOffset(Rect32* result, const Point32* offset);
    int Equals(const Rect32* other);
    Rect32* SetPositionAndSize(int x, int y, int width, int height);
    Rect32* MoveCenterTo(const Point32* center);
    void UnionWith(const Rect32* other);
    Rect32() {}
    Rect32(int left, int top, int right, int bottom) : left(left), top(top), right(right), bottom(bottom) {}
    Rect32* SubtractOffset(Rect32* result, const Point32* offset)
    {
        *result = SubtractOffset(offset);
        return result;
    }

    int left;
    int top;
    int right;
    int bottom;
};

// Point containing signed thirty-two-bit x and y coordinates.
class Point32
{
public:
    Point32* Multiply(Point32* result, int scale);
    Point32* Divide(Point32* result, int divisor);
    Point32* Add(Point32* result, const Point32* other);
    int IsInside(const Rect32* bounds);
    Point32* Assign(const Point16* source);
    int ClampToRect(const Rect32* bounds);
    Point32* ShiftLeft(Point32* result, unsigned int shift);
    Point32* ShiftRight(Point32* result, unsigned int shift);
    Point32* Subtract(Point32* result, const Point32* other);
    int IsNotEqual(const Point32* other);
    unsigned int DistanceTo(int x, int y);
    Point32* Offset(const Point32* offset);
    Point32()
    {
    }
    Point32(int x, int y) : x(x), y(y)
    {
    }

    int x;
    int y;
};

// Integer circle with a center point, radius, and cached squared radius.
class Circle
{
public:
    int ClassifyPoint(const Point32* point);
    int ClassifyRectangle(const Rect32* rectangle);
    Rect32* GetBoundingRectangle(Rect32* bounds);
    Circle* Initialize(const Point32* position, unsigned int radius);
    void Persist(CVXPersistStream* archive);

    Point32 center;
    int radius;
    int radiusSquared;
};

// Rasterized line intersection state containing a found flag, hit point, and rectangle.
class LineRectangleHit
{
public:
    LineRectangleHit(int left, int top, int right, int bottom);
    Point32* GetHitPoint(Point32* result);

    int found;
    Point32 hitPoint;
    Rect32 bounds;
};

// A word assembled from two sixteen-bit halves.
struct PackedWord
{
    int IsNotEqual(const PackedWord* other);
    PackedWord()
    {
    }
    PackedWord(unsigned int lowHalf, unsigned int highHalf)
        : value((lowHalf & 0xffffu) | (highHalf << 16))
    {
    }

    unsigned int value;
};
#pragma pack(pop)

const Rect16* SubtractRectangle(const Rect16* bounds, const Rect16* cut, Rect16* leftPart, Rect16* topPart, Rect16* rightPart, Rect16* bottomPart);
int IsRectangleContained(const Rect16* inner, const Rect16* outer);
int TranslateRectangleIntoBounds(Rect16* rect, const Rect16* bounds);
void ClipRectangles(Rect16* rectangles, short* count, const Rect16* clip);
const char* AddRectanglesToRegion(Rect16* buffer, short* size, int capacity, const Rect16* source, int count);
const char* SubtractRectangles(Rect16* buffer, short* count, short capacity, const Rect16* clips, short clipCount);
int SubtractSecondWordsWithLeftPointerPrefix(const void* left, const void* right);
int SubtractFirstWordsWithLeftPointerPrefix(const void* left, const void* right);
const char* NormalizeRectangleUnion(Rect16* rectangles, short remaining, Rect16* output, short* outputCount);
int MultiplyDivide(int multiplicand, int multiplier, int divisor);
Point32* ScaleDirectionToLength(Point32* result, int x, int y, int length);
unsigned int IntegerSquareRoot(unsigned int value);
double CalculateEuclideanDistance(int x1, int y1, int x2, int y2);
void AppendLinePoints(int x, int y, int endX, int endY, stl::vector<IntPair>** output);
int CalculateSquaredDistance(int x1, int y1, int x2, int y2);
bool IntersectLineSegments(int x1, int y1, int x2, int y2, int x3, int y3, int x4, int y4, Point32* intersection);
void FindFirstLineRectangleHit(int x, int y, int endX, int endY, LineRectangleHit* hit);
int GetVectorAngleDegrees(int x, int y);
unsigned int GetVectorLength(int x, int y);
int GetVectorCosinePercent(int x1, int y1, int x2, int y2);
int ClampInt(int value, int lowerBound, int upperBound);
short ClassifyRectangleCircleIntersection(const Rect32* rectangle, int centerX, int centerY, int radius);
Point32* OffsetPointAwayFromPoint(Point32* result, int x, int y, int otherX, int otherY, int distance);
unsigned int ComputeVectorLength(int x, int y);
int Rect16_ContainsPoint(const Point16* bounds, const Point16* point);

extern unsigned char g_integerSquareRootTable[256];
extern const double kVectorAngleHalfTurnRadians;
extern const double kVectorAngleDegreesPerRadian;
extern const double kVectorAngleFullTurnRadians;
extern const double kVectorNearZeroTolerance;
