#pragma once
// Мягкое восстановление после SIGSEGV/SIGBUS в «только читающем» участке (5.11): физика контактов персонажа (UpdateDynamicDamage)
// и проектор теней R1 падали по мусорному указателю у разных игроков (Android, iOS) раз в 15-30 минут. Участок вызывается через
// XR_SAFE_CALL: обработчик сигнала (log.cpp) при падении внутри возвращает управление на sigsetjmp, и кадр просто идёт дальше.
// Только для кода, который не пишет в общие структуры до места падения.
#if !defined(_WIN32)
#include <setjmp.h>
#include "xrCore/xrCore.h"
extern XRCORE_API thread_local sigjmp_buf* g_xr_safe_jmp;
extern XRCORE_API volatile int g_xr_safe_hits;
// Выполняет code; возвращает false, если внутри был сигнал падения.
#define XR_SAFE_CALL(ok_var, code)                           do                                                      {                                                           sigjmp_buf xr_jb_;                                      sigjmp_buf* xr_prev_ = g_xr_safe_jmp;                   g_xr_safe_jmp = &xr_jb_;                                if (sigsetjmp(xr_jb_, 1) == 0)                          {                                                           code;                                                   (ok_var) = true;                                    }                                                       else                                                        (ok_var) = false;                                   g_xr_safe_jmp = xr_prev_;                           } while (0)
#else
#define XR_SAFE_CALL(ok_var, code) do { code; (ok_var) = true; } while (0)
#endif
