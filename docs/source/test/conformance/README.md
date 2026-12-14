The layer suite: one test per layer vector of the pinned kit, named by its id, in one table the runner runs and the coverage test reads. Each reads its vector from the kit at run time, so the suite follows the kit commit `repo.json` pins. How the suite and its coverage check work is [the conformance doc](../../../conformance.md)'s.

<!-- generated: source-children -->
- [coverage_test.c](../../../../test/conformance/coverage_test.c) - fails on a vector of the kit no test names, and on a test or exemption the kit's language list does not allow
- [host_plugin.c](../../../../test/conformance/host_plugin.c) - the C plugin a `host` vector copies to each plugin's entry, doing what its steps file says
- [host_plugin_relay.c](../../../../test/conformance/host_plugin_relay.c) - the C plugin's relay: the implementation of the kit's `stub-host.relay` it provides, and the steps it calls one through
- [host_plugin_relay.h](../../../../test/conformance/host_plugin_relay.h) - what the C plugin calls of its relay
- [host_plugin_tally.c](../../../../test/conformance/host_plugin_tally.c) - the C plugin's tally: an implementation of the kit's `stub-host.tally` offering only the operations a vector names
- [host_plugin_tally.h](../../../../test/conformance/host_plugin_tally.h) - what the C plugin calls of its tally
- [layer_vectors.c](../../../../test/conformance/layer_vectors.c) - the table of tests, one per vector, each witnessing it and holding the run to `then`
- [layer_vectors.h](../../../../test/conformance/layer_vectors.h) - the suite's table, shared by the runner and the coverage test
- [layer_vectors_test.c](../../../../test/conformance/layer_vectors_test.c) - runs every test of the table against the real core, the echo library and the described library
<!-- end generated -->
