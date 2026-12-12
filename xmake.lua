-- StarNote: a journal app for StarPhone Pro Max (SFSE plugin using StarPhoneAPI.h), built on CommonLibSF (libxse)
includes("lib/commonlibsf")

set_project("StarNote")
set_version("1.0.1")
set_license("GPL-3.0")
set_languages("c++23")
set_warnings("allextra")

add_rules("mode.debug", "mode.releasedbg")

add_requires("nlohmann_json")

target("StarNote")
    add_rules("commonlibsf.plugin", {
        name = "StarNote",
        author = "Stevenzsc",
        description = "StarNote: a journal app for StarPhone Pro Max"
    })
    add_files("src/**.cpp")
    add_includedirs("src", "include")
    add_packages("nlohmann_json")
    add_cxflags("/utf-8")
    add_syslinks("user32")
