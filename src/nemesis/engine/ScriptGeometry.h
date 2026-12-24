#pragma once

class Rect32;
class ScriptStack;

int Script_PushDefaultRect(ScriptStack& stack);
int Script_PushRect(ScriptStack& stack, const Rect32* source);
int Script_PopRect(ScriptStack& stack);
int Script_rect_right(ScriptStack& stack);
int Script_rect_bottom(ScriptStack& stack);
int Script_rect_left(ScriptStack& stack);
int Script_rect_top(ScriptStack& stack);
int Script_rect_right_2(ScriptStack& stack);
int Script_rect_bottom_2(ScriptStack& stack);
int Script_rect_width(ScriptStack& stack);
int Script_rect_height(ScriptStack& stack);
int Script_rect_Set(ScriptStack& stack);
int Script_IntersectRects(ScriptStack& stack);
int Script_AddRects(ScriptStack& stack);
int Script_rect_Center(ScriptStack& stack);
int Script_rect_Assign(ScriptStack& stack);
int Script_Equal_6(ScriptStack& stack);
int Script_NotEqual_5(ScriptStack& stack);
int Script_point_DefaultConstruct(ScriptStack& stack);
int Script_point_x(ScriptStack& stack);
int Script_point_y(ScriptStack& stack);
int Script_Point(ScriptStack& stack);
int Script_point_x_2(ScriptStack& stack);
int Script_point_y_2(ScriptStack& stack);
int Script_point_Set(ScriptStack& stack);
int Script_Point_Add(ScriptStack& stack);
int Script_Point_Subtract(ScriptStack& stack);
int Script_Point_Multiply(ScriptStack& stack);
int Script_Point_Divide(ScriptStack& stack);
int Script_point_InRect(ScriptStack& stack);
int Script_point_IntoRect(ScriptStack& stack);
int Script_Point_Assign(ScriptStack& stack);
int Script_Equal_7(ScriptStack& stack);
int Script_NotEqual_6(ScriptStack& stack);
int Script_Dist(ScriptStack& stack);
int Script_point_SetLen(ScriptStack& stack);
int Script_point_Len(ScriptStack& stack);
int Script_point_Rot(ScriptStack& stack);

extern const double kRadiansPerDegree;
