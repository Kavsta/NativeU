"""The exit-code table. It is a contract: the UI, CI and agents rely on it."""

OK = 0
USAGE = 2
PREREQUISITE = 3
GAME = 4          # not found, or not a supported form
UNKNOWN = 5       # not the known version of the title
REFUSED = 6       # safety: key file, output place, lock held
DISK = 7          # below the disk floor
INTERRUPTED = 130

# A failed step exits 10 + its position here. The positions never change; new steps go at the end.
STEP_IDS = ("inspect", "source", "recompile", "runtime", "packs", "package", "verify", "sd-plan")


def step_code(step):
    return 10 + STEP_IDS.index(step)


class NuError(Exception):
    def __init__(self, code, message):
        super().__init__(message)
        self.code = code
