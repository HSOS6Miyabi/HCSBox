# Linux Guest Tool CPU and NUMA observations

The existing **System information** panel and `--query-guest … system …`
report may contain `LinuxCpuTopology`. Windows and older guest agents omit it.
`LogicalProcessorCount` keeps its old meaning and is not used to fill missing
topology fields.

The Linux field comes from the guest kernel's read-only
[sysfs CPU and NUMA lists](https://kernel.org/doc/html/v6.18/admin-guide/abi-stable-files.html).
`OnlineCpus` is the guest-wide online list, while `Numa.Nodes[].Cpus` is the
kernel's CPU membership list for that node, not a claim that every member is
online. The reads do not form an atomic snapshot. A reported empty node
membership has a count of zero. Missing, unreadable, invalid, or over-limit
lists have a status but no count or list. A partial NUMA result preserves
usable nodes and records which listed nodes could not be read; the tool does
not infer a single-node layout. The observation is capped at 32 nodes and
384 bytes per input list.

These data do not prove the VM's configured vCPU count, host CPU group,
processor affinity or actual HCS allocation. Collecting them neither changes
CPU state nor requires a new privileged RPC.
