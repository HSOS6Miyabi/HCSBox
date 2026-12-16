"""Portable runtime-memory observation and product presentation checks."""
import os
from pathlib import Path
import subprocess
import tempfile

root = Path(__file__).resolve().parents[1]
fixture = r'''
#include "NanaBox/DynamicMemoryObservation.h"
#include <cassert>
#include <string_view>
using NanaBox::DynamicMemoryObservation;
using namespace std::chrono_literals;
int main()
{
    DynamicMemoryObservation sample;
    auto epoch = DynamicMemoryObservation::Clock::time_point{};
    auto initial = sample.Describe(epoch, true, false, false, false);
    assert(std::string_view(initial.Condition) == "Unavailable" && !initial.AgeSeconds);
    sample.Record(epoch);
    assert(sample.Describe(epoch, true, false, false, false).AgeSeconds == 0);
    auto delayed = sample.Describe(epoch + 3999ms, true, false, false, false);
    assert(std::string_view(delayed.Condition) == "LastObserved" && delayed.AgeSeconds == 3);
    auto paused = sample.Describe(epoch + 8s, true, true, false, false);
    assert(std::string_view(paused.Condition) == "Suspended" && paused.AgeSeconds == 8);
    assert(std::string_view(sample.Describe(epoch, false, false, false, false).Condition) == "Disabled");
    assert(std::string_view(sample.Describe(epoch, true, true, true, false).Condition) == "ResizePending");
    assert(std::string_view(sample.Describe(epoch, true, false, true, true).Condition) == "ResizeUnconfirmed");
    assert(std::string_view(sample.Describe(epoch, true, false, false, true).Condition) == "AdjustmentHalted");
    sample.Record(epoch + 10s);
    assert(!sample.Describe(epoch + 9s, true, false, false, false).AgeSeconds);
    assert(sample.Describe(epoch + 11s, true, false, false, false).AgeSeconds == 1);
    sample.Clear();
    assert(!sample.Describe(epoch + 99s, true, false, false, false).AgeSeconds);
}
'''
with tempfile.TemporaryDirectory() as work:
    source = Path(work) / "observation.cpp"
    binary = Path(work) / "observation"
    source.write_text(fixture)
    subprocess.run([os.environ.get("CXX", "c++"), "-std=c++17", "-Wall", "-Wextra", "-Werror",
                    "-I", str(root), str(source), "-o", str(binary)], check=True)
    subprocess.run([str(binary)], check=True)
worker = (root / "NanaBox/HcsDynamicMemory.h").read_text()
view = (root / "NanaBox/NativeRuntimeLifecycleView.h").read_text()
assert worker.count('State["AssignedMiB"] =') == 1
assert worker.count("RecordAssignment(*Assigned, ObservedAt)") == 3
assert worker.count('State.erase("AssignedMiB")') == 1 and "AssignmentObservation.Clear()" in worker
assert "if (Readback) AssignmentObservation.Record(ReadbackAt)" in worker
status = worker.split("Json Status() const", 1)[1].split("SaveSpaceBudgetMiB", 1)[0]
assert "ReadAssignment(" not in status and "Query(" not in status and "PendingTargetMiB" in status
assert 'appendMiB("TargetMiB"' not in view
assert "Last HCS assignment observed" in view and "observation age unknown" in view
assert 'appendMiB("PendingTargetMiB",L"Requested but not confirmed:' in view
print("Dynamic memory observation age, lifecycle evidence and UI fixtures passed")
