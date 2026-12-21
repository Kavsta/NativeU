# Grouping guest memory checks

A straight-line run of loads and stores can use the same base register more than once. The experimental [C++20 planner](../nWiiURecomp/include/nwiiu/recomp/checked_span_group.h) describes the smallest byte range that covers the accesses for each base. It keeps the original operation order and requests the union of read and write permissions for each range.

For example, two four-byte reads at offsets 0 and 8 need a 12-byte readable range. A second base with two writes needs its own writable range. A caller can check two spans for the four operations. Checking the gap between accesses is conservative and may cause a valid scalar sequence to fall back.

## Integration contract

1. At generation time, pass only straight-line operations with register-relative addressing. Split at changes to the instruction budget, control flow, tracing, patches, callbacks or any other observable boundary. Exclude instructions with unmodelled side effects. Resolve special base semantics before considering a group.
2. Use `form_group` to reject dependencies on modified base registers, invalid registers, excessive ranges and groups that save too few checks. The plan is immutable. A rejected plan keeps the existing scalar sequence.
3. At execution time, `check_group` takes the register snapshot, page size and a side-effect-free permission callback. The callback must verify the entire range, mapping lifetime, effective permissions, watchpoints, reservations and instrumentation. Never use the preflight result across invalidation or a concurrent mapping change.
4. If any range wraps, crosses a page or fails a check, begin the original scalar path at the first instruction. Preserve the fault PC and any earlier completed stores. On success, maintain guest access order, endianness and alias semantics even when two different registers point at the same bytes.

The planner returns guest ranges only. This prototype allocates vectors and has no connection to the live code generator or dispatcher. Before any rollout, measure the generated guards, stack traffic, misses and frame times against the scalar path in both run orders. Count savings alone do not establish a speedup.

## Test

From a configured NativeU build directory, run the following commands.

```sh
cmake --build . --target checked_span_group_test
ctest -R '^checked_span_group_test$' --output-on-failure
```

The [synthetic fixture](../nWiiURecomp/tests/checked_span_group_test.cpp) checks ordered metadata, overlapping base addresses, permissions, register dependencies, unmapped and cross-page ranges, and the 32-bit address boundary. It needs no title inputs.
