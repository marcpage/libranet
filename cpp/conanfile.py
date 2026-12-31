"""Conan recipe for building the C++ Libranet node with CMake and Ninja."""

from conan import ConanFile
from conan.tools.build import check_min_cppstd
from conan.tools.cmake import CMake, CMakeToolchain, cmake_layout


class LibranetConan(ConanFile):
    """The settings, layout, and generated CMake files for the C++ node."""

    settings: tuple[str, ...] = ("os", "compiler", "build_type", "arch")
    generators: str = "CMakeDeps"

    def requirements(self) -> None:
        """miniz, which the storage library reads content archives with;
        OpenSSL, which the crypto library is built on; SQLite, which the db
        library is built on; yaml-cpp, which reads the node's settings file;
        zlib, which the storage library compresses with; and, but on macOS,
        utf8proc, which the unicode library normalizes with."""
        self.requires("miniz/3.1.2")
        self.requires("openssl/3.5.9")
        self.requires("sqlite3/3.54.1")
        self.requires("yaml-cpp/0.9.0")
        self.requires("zlib/1.3.1")

        if self.settings.os != "Macos":
            self.requires("utf8proc/2.12.0")

    def build_requirements(self) -> None:
        """GoogleTest, which only the tests use."""
        self.test_requires("gtest/1.18.0")

    def layout(self) -> None:
        """Put the build in build/<build type>, with presets for CMake."""
        cmake_layout(self)

    def validate(self) -> None:
        """Refuse a profile whose C++ standard is older than C++17."""
        check_min_cppstd(self, "17")

    def generate(self) -> None:
        """Write a CMake toolchain that builds with Ninja."""
        toolchain = CMakeToolchain(self, generator="Ninja")
        toolchain.generate()

    def build(self) -> None:
        """Configure, build, and run the tests with CMake, for `conan build`."""
        cmake = CMake(self)
        cmake.configure()
        cmake.build()
        cmake.test()
