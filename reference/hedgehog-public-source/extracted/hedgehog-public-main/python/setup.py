"""Builds the wheel with ``libogxm.so`` inside it.

The library is ``OGXM_LIB`` when set (a release build hands in the one it built
under manylinux), otherwise it is built here from the source tree this directory
sits in, with portable SIMD flags and its own object directory so a native
build's objects never leak into a wheel. The wheel is tagged for the platform,
not pure: it carries a shared object.
"""

import os
import shutil
import subprocess
from pathlib import Path

from setuptools import Distribution, setup
from setuptools.command.bdist_wheel import bdist_wheel
from setuptools.command.build_py import build_py

HERE = Path(__file__).resolve().parent
TREE = HERE.parent


def _library() -> Path:
    if os.environ.get("OGXM_LIB"):
        return Path(os.environ["OGXM_LIB"])
    out = TREE / "build" / "wheel"
    # PORTABLE is this tree's flag and NATIVE=0 the public mirror's; each ignores the other.
    subprocess.run(["make", "-C", str(TREE), "PORTABLE=1", "NATIVE=0", f"OBJ_DIR={out}/obj",
                    f"BUILD_DIR={out}", f"{out}/libogxm.so"], check=True)
    return out / "libogxm.so"


class BuildPyWithLibrary(build_py):
    def run(self):
        super().run()
        shutil.copy2(_library(), Path(self.build_lib) / "ogxm" / "libogxm.so")


class BinaryDistribution(Distribution):
    def has_ext_modules(self):
        return True


class PlatformWheel(bdist_wheel):
    def get_tag(self):
        _, _, plat = super().get_tag()
        return "py3", "none", plat


setup(distclass=BinaryDistribution,
      cmdclass={"build_py": BuildPyWithLibrary, "bdist_wheel": PlatformWheel})
