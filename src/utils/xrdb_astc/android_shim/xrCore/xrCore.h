#pragma once
#include "stdafx.h"

// xrdb_astc does not need the engine filesystem; Core is only a lifecycle stub
// so the tool can reuse LzHuf/trivial_encryptor/rt_compressor directly.
struct xrCoreStub
{
    void Initialize(pcstr, pcstr, bool, pcstr = nullptr, bool = false) {}
    void _destroy() {}
};
static xrCoreStub Core;
