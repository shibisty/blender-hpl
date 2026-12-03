// Force-included into the HPL2 tree on GCC (Linux check build): headers that newer libstdc++ no longer
// pulls in implicitly. The engine sources are not changed.
#pragma once
#ifdef __cplusplus
#include <cstring>
#include <cstdlib>
#include <cstdio>
#include <climits>
#include <algorithm>
#endif
