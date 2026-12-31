# EasyCore-gOpen5GS Valgrind notes

Use a debug build on Linux. The unit suite can run without the MongoDB instance or TUN required by integration tests.

```sh
meson test -C build-debug --no-rebuild --suite unit --wrapper 'valgrind --error-exitcode=1 --leak-check=full --show-leak-kinds=all'
```

Keep Meson output and any Valgrind logs in the private build workspace. For integration analysis, run inside the [isolated test environment](../../docs/easycore/TESTING.md) and reuse the `mongoc.suppressions` and `freeDiameter.suppressions` in this directory where applicable. The [validation record](../../docs/easycore/PHASE-0.5.md) documents observed baseline results.
