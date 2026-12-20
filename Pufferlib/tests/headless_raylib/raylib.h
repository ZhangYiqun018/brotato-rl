#pragma once
// Headless raylib declarations for CPU-only tests that include ocean/brotato/brotato.h
// without linking libraylib.a or opening a desktop window.

#include <stdarg.h>
#include <stdbool.h>
#include <stdio.h>

typedef struct Color { unsigned char r, g, b, a; } Color;
typedef struct Vector2 { float x, y; } Vector2;
typedef struct Rectangle { float x, y, width, height; } Rectangle;
typedef struct Texture2D { unsigned int id; int width, height, mipmaps, format; } Texture2D;

#define WHITE ((Color){255, 255, 255, 255})
#define RAYWHITE ((Color){245, 245, 245, 255})
#define GRAY ((Color){130, 130, 130, 255})

enum {
    KEY_W = 87, KEY_S = 83, KEY_A = 65, KEY_D = 68,
    KEY_UP = 265, KEY_DOWN = 264, KEY_LEFT = 263, KEY_RIGHT = 262,
    KEY_ESCAPE = 256, KEY_TAB = 258,
    TEXTURE_FILTER_BILINEAR = 1,
};

static inline bool FileExists(const char* fileName) { (void)fileName; return false; }
static inline Texture2D LoadTexture(const char* fileName) { (void)fileName; Texture2D t = {0, 0, 0, 0, 0}; return t; }
static inline void SetTextureFilter(Texture2D texture, int filter) { (void)texture; (void)filter; }
static inline bool IsWindowReady(void) { return false; }
static inline void InitWindow(int w, int h, const char* title) { (void)w; (void)h; (void)title; }
static inline void CloseWindow(void) {}
static inline void SetTargetFPS(int fps) { (void)fps; }
static inline bool IsKeyDown(int key) { (void)key; return false; }
static inline void BeginDrawing(void) {}
static inline void EndDrawing(void) {}
static inline void ClearBackground(Color c) { (void)c; }
static inline void DrawLine(int x1, int y1, int x2, int y2, Color c) { (void)x1; (void)y1; (void)x2; (void)y2; (void)c; }
static inline void DrawCircle(int cx, int cy, float r, Color c) { (void)cx; (void)cy; (void)r; (void)c; }
static inline void DrawCircleLines(int cx, int cy, float r, Color c) { (void)cx; (void)cy; (void)r; (void)c; }
static inline void DrawRectangle(int x, int y, int w, int h, Color c) { (void)x; (void)y; (void)w; (void)h; (void)c; }
static inline void DrawRectangleLines(int x, int y, int w, int h, Color c) { (void)x; (void)y; (void)w; (void)h; (void)c; }
static inline void DrawRectanglePro(Rectangle rec, Vector2 origin, float rot, Color c) { (void)rec; (void)origin; (void)rot; (void)c; }
static inline void DrawTexturePro(Texture2D tex, Rectangle src, Rectangle dst, Vector2 origin, float rot, Color tint) {
    (void)tex; (void)src; (void)dst; (void)origin; (void)rot; (void)tint;
}
static inline void DrawText(const char* text, int x, int y, int fontSize, Color c) { (void)text; (void)x; (void)y; (void)fontSize; (void)c; }
static inline const char* TextFormat(const char* fmt, ...) {
    static char buf[512];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    return buf;
}
