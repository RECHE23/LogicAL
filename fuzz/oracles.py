"""What the fuzz campaigns do when an oracle is absent: skip, unless LOGICAL_REQUIRE_ORACLES is set (as in CI),
where a campaign that cannot compare must fail rather than pass without having run."""
import os
import sys


def required():
    """Whether every oracle must be present (LOGICAL_REQUIRE_ORACLES set to anything but empty or 0)."""
    return os.environ.get("LOGICAL_REQUIRE_ORACLES", "") not in ("", "0")


def missing(message):
    """Reports an absent oracle and exits: 1 where oracles are required, 0 (skipped) otherwise."""
    if required():
        print(f"{message}; LOGICAL_REQUIRE_ORACLES is set: failing")
        sys.exit(1)
    print(message)
    sys.exit(0)
