from conan import ConanFile
from conan.tools.cmake import CMake, CMakeToolchain, cmake_layout


class ScpiEngineConan(ConanFile):
    name = "scpi-engine"
    version = "1.0.0"
    license = "MIT"
    author = "Manprit"
    description = "SCPI parser, simulated instrument and TCP server (C++17)"
    topics = ("scpi", "ieee-488.2", "instrument")
    settings = "os", "compiler", "build_type", "arch"
    options = {"shared": [False], "fPIC": [True, False]}
    default_options = {"shared": False, "fPIC": True}
    exports_sources = "CMakeLists.txt", "include/*", "src/*", "bench/*", "tests/unit.cpp", "fuzz/*"

    def config_options(self):
        if self.settings.os == "Windows":
            del self.options.fPIC

    def layout(self):
        cmake_layout(self)

    def generate(self):
        tc = CMakeToolchain(self)
        tc.variables["SCPI_BUILD_TOOLS"] = False
        tc.variables["SCPI_NATIVE"] = False  # the C ABI DLL is for the .NET host, not this package
        tc.generate()

    def build(self):
        cmake = CMake(self)
        cmake.configure()
        cmake.build()

    def package(self):
        CMake(self).install()

    def package_info(self):
        self.cpp_info.libs = ["scpi"]
        self.cpp_info.set_property("cmake_file_name", "scpi-engine")
        self.cpp_info.set_property("cmake_target_name", "scpi::scpi")
        if self.settings.os == "Windows":
            self.cpp_info.system_libs = ["ws2_32"]
        elif self.settings.os == "Linux":
            self.cpp_info.system_libs = ["pthread"]
