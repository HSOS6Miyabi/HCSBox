#include <Windows.h>
#include "XamlQuitPolicy.h"

// Redirect only the quit calls made by the pinned Mile.Xaml source.
#define PostQuitMessage NanaBoxMileXamlPostQuitMessage
#include <Mile.Xaml.cpp>
#undef PostQuitMessage
