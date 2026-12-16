#include "../NanaBox/GpuInspectionSelectionEpoch.h"

int main()
{
    NanaBox::GpuInspectionSelectionEpoch epoch;
    auto const original=epoch.Capture();
    if(!epoch.Current(original))return 1;
    epoch.SelectionChanged();
    auto const revised=epoch.Capture();
    if(epoch.Current(original)||!epoch.Current(revised))return 2;
    // Changing away and back does not resurrect an earlier observation.
    epoch.SelectionChanged();
    if(epoch.Current(original)||epoch.Current(revised)||!epoch.Current(epoch.Capture()))return 3;
}
