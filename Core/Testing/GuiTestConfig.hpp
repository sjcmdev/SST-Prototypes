#pragma once
#define IMGUI_ENABLE_TEST_ENGINE
#define IMGUI_DEBUG_HIGHLIGHT_ALL_ID_CONFLICTS
#define IMGUI_TEST_ENGINE_ENABLE_CAPTURE 1
#define IMGUI_TEST_ENGINE_ENABLE_STD_FUNCTION 1
#define IMGUI_TEST_ENGINE_ENABLE_COROUTINE_STDTHREAD_IMPL 1
// Keep assertions active in optimized test targets; no interactive CRT dialog in CI.
extern void SstGuiTestAssert(const char*, const char*, int);
#define IM_ASSERT(expr) ((expr) ? (void)0 : SstGuiTestAssert(#expr, __FILE__, __LINE__))
