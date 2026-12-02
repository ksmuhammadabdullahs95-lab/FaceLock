#pragma once
#include <cstdio>
#include <cstdlib>
static int g_fail = 0, g_pass = 0;
#define CHECK(c) do { if (c) ++g_pass; else { ++g_fail; std::printf("  FAIL %s:%d  %s\n", __FILE__, __LINE__, #c); } } while (0)
#define TEST(name) static void name(); struct name##_reg { name##_reg() { std::printf("[ RUN ] %s\n", #name); name(); } } name##_inst; static void name()
#define TEST_MAIN() int main() { std::printf("%d checks passed, %d failed\n", g_pass, g_fail); return g_fail ? 1 : 0; }
