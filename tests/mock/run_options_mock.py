#!/usr/bin/env python3
"""Exercise scalar and array options against the LD_PRELOADed mock libsane.

Invoked as a subprocess by tests/test_array_options.py with LD_PRELOAD set to
the compiled mock shim and ARRAY_MOCK_SCENARIO naming the checks to run.
Exits 0 on success, non-zero otherwise.
"""
import os
import sys
from pathlib import Path

sys.path.insert(0, os.environ.get("ARRAY_MOCK_REPO_ROOT",
                                  str(Path(__file__).resolve().parents[2])))

import sane  # noqa: E402  (needs the repo root on sys.path first)


def read_scalars_and_vectors(dev):
    assert dev.int_scalar == 42
    assert dev.fixed_scalar == 1.5
    assert dev.bool_scalar == 1
    assert dev.string_scalar == "abc"
    assert dev.int_array == [7, 8, 9, 10, 11, 12]
    assert dev.fixed_array == [9.5, 8.5, 7.5]
    assert dev.int_array_range == [4, 6, 8, 10, 12, 14]
    assert dev.int_array_word_list == [1, 2, 3, 1, 2, 3]

    options = {option[1]: option for option in dev.get_options()}
    assert options["int-array"][6] == 24, options["int-array"]
    assert options["fixed-array"][6] == 12, options["fixed-array"]
    assert options["string-scalar"][6] == 32, options["string-scalar"]
    assert options["int-array-range"][8] == (0, 255, 1)
    assert options["int-array-word-list"][8] == [1, 2, 3]

    assert dev["int_array"].max_values == 6
    assert dev["fixed_array"].max_values == 3
    assert dev["int_scalar"].max_values == 1
    assert dev["string_scalar"].max_values == 1
    assert dev["bool_scalar"].max_values == 1


def malformed_descriptor(dev):
    try:
        dev.int_array_malformed
    except Exception as exc:  # noqa: BLE001 - assert on the reported message
        assert "Invalid numeric option size" in str(exc), exc
    else:
        raise AssertionError("malformed descriptor was accepted")

    try:
        dev.int_array_malformed = [1]
    except Exception as exc:  # noqa: BLE001 - assert on the reported message
        assert "Invalid numeric option size" in str(exc), exc
    else:
        raise AssertionError("malformed descriptor accepted a write")


def inactive_option(dev):
    try:
        dev.int_array_inactive
    except AttributeError:
        return
    raise AssertionError("inactive option was readable")


def write_scalars_and_vectors(dev):
    dev.int_scalar = 7
    assert dev.int_scalar == 7
    dev.fixed_scalar = 2
    assert dev.fixed_scalar == 2.0
    dev.bool_scalar = 0
    assert dev.bool_scalar == 0

    dev.int_array = [1, 2, 3, 4, 5, 6]
    assert dev.int_array == [1, 2, 3, 4, 5, 6]
    dev.int_array = (6, 5, 4, 3, 2, 1)
    assert dev.int_array == [6, 5, 4, 3, 2, 1]

    dev.fixed_array = [1, 2, 3]
    assert dev.fixed_array == [1.0, 2.0, 3.0]
    dev.fixed_array = (4.5, 5.5, 6.5)
    assert dev.fixed_array == [4.5, 5.5, 6.5]

    dev.int_array_range = [0, 1, 2, 3, 4, 5]
    assert dev.int_array_range == [0, 1, 2, 3, 4, 5]
    dev.int_array_word_list = [1, 2, 3, 1, 2, 3]
    assert dev.int_array_word_list == [1, 2, 3, 1, 2, 3]


def rejected_writes(dev):
    original = dev.int_array
    for bad in (7, [1, 2, 3], [1, 2, 3, 4, 5, "6"], "123456", b"123456"):
        try:
            dev.int_array = bad
        except (TypeError, ValueError):
            pass
        else:
            raise AssertionError("accepted invalid int vector %r" % (bad,))
        assert dev.int_array == original, "vector changed after %r" % (bad,)

    original_fixed = dev.fixed_array
    for bad in (1.5, [1, 2], [1, 2, "x"]):
        try:
            dev.fixed_array = bad
        except (TypeError, ValueError):
            pass
        else:
            raise AssertionError("accepted invalid fixed vector %r" % (bad,))
        assert dev.fixed_array == original_fixed, (
            "fixed vector changed after %r" % (bad,)
        )


def main():
    scenario = os.environ.get("ARRAY_MOCK_SCENARIO", "read")
    sane.init()
    dev = sane.open("mock:0")

    if scenario == "read":
        read_scalars_and_vectors(dev)
    elif scenario == "malformed":
        malformed_descriptor(dev)
    elif scenario == "inactive":
        inactive_option(dev)
    elif scenario == "write":
        write_scalars_and_vectors(dev)
    elif scenario == "errors":
        rejected_writes(dev)
    else:
        print("unknown scenario", scenario)
        return 2

    print("OK", scenario)
    return 0


if __name__ == "__main__":
    sys.exit(main())
