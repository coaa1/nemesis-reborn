#pragma once
#include "stl/vector.h"
#include "base/Geometry.h"

class CDC;
class Point32;
class Rect32;

void BuildProjectedWorldRectangleOutline(int left, int top, int right, int bottom, stl::vector<Point32>* points);
void BuildProjectedWorldCircleOutline(int centerX, int centerY, int radius, stl::vector<Point32>* points);
void BuildProjectedWorldCircleEdgeBounds(int centerX, int centerY, int radius, stl::vector<Rect32>* output);
void BuildProjectedWorldRectangleEdgeBounds(int left, int top, int right, int bottom, stl::vector<Rect32>* output);
void DrawClosedPolylineAndReleasePoints(CDC* renderer, stl::vector<Point32> points, unsigned int color);
void DrawProjectedWorldRectangleOutline(void* renderer, int left, int top, int right, int bottom, int color);
void DrawProjectedWorldCircleOutline(void* renderer, int centerX, int centerY, int radius, int color);
Rect32* ComputeProjectedWorldRectangleBounds(Rect32* result, int left, int top, int right, int bottom);
Rect32* ComputeProjectedRadiusBounds(Rect32* result, int centerX, int centerY, int radius);
void DrawIsometricCircleOutline(void* renderer, int centerX, int centerY, int radius, int color);

extern const float kBoundarySamplingFraction;
extern const double kCircleSweepRadians;
