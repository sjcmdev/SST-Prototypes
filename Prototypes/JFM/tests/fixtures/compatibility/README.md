Synthetic compatibility project: three curves, 21 points each, generated from
I = (n*n + curve_index + 1) * 1e-6 A and V = n/20 V. No measurements.

The saved paths intentionally do not exist. Native and IMP-45 tests first open
that legacy reference-only project, then relink a copy to the adjacent DAT files
and check materialized data, IDs, options and metadata after reopening.
