add_rules("mode.debug", "mode.release")

set_policy("build.fence", true)

add_repositories("levimc-repo https://github.com/LiteLDev/xmake-repo.git")

option("target_type")
    set_default("client")
    set_showmenu(true)
    set_values("client")
option_end()

add_requires("levilamina 26.60.14", {configs = {target_type = "client"}})
add_requires("levibuildscript")

if not has_config("vs_runtime") then
    set_runtimes("MD")
end

set_languages("c11", "c++20")
add_defines("NOMINMAX", "UNICODE")
add_cxflags("/utf-8", "/W4", "-Wno-missing-field-initializers", {tools = {"clang_cl"}})
add_includedirs("include", "src")

local version = "0.1.0"

-- needs / follows: names of mods that have to be there / that load first if they are there
local function levi_mod(description, needs, follows)
    local function names(list)
        local out = {}
        for _, name in ipairs(list or {}) do
            table.insert(out, format('{ "name": "%s" }', name))
        end
        return table.concat(out, ", ")
    end
    set_toolchains("clang-cl")
    add_rules("@levibuildscript/linkrule")
    add_rules("@levibuildscript/modpacker", {
        modVersion = version,
        modDescription = description,
        modDependencies = names(needs),
        modOptional = names(follows)
    })
    set_kind("shared")
    set_symbols("debug")
    add_defines("_HAS_CXX23=1")
    set_exceptions("none")
    add_cxflags(
        "/EHa",
        "/EHs",
        "-Wno-microsoft-cast",
        "-Wno-invalid-offsetof",
        "-Wno-c++2b-extensions",
        "-Wno-microsoft-include",
        "-Wno-overloaded-virtual",
        "-Wno-ignored-qualifiers",
        "-Wno-missing-field-initializers",
        "-Wno-potentially-evaluated-expression",
        "-Wno-pragma-system-header-outside-header",
        {tools = {"clang_cl"}}
    )
    add_shflags("/PDBALTPATH:%_PDB%", {force = true})
    add_packages("levilamina")
end

target("Harness")
    levi_mod("Shared C API hub that lets LeviLamina client mods work together")
    add_headerfiles("include/(harness/*)")
    add_files("src/core/*.cpp", "src/host/*.cpp")
    after_build(function (target)
        local out = path.join(os.projectdir(), "bin", target:name(), "include", "harness")
        os.mkdir(out)
        os.cp(path.join(os.projectdir(), "include", "harness", "*"), out)
    end)

target("ExamplePeerA")
    set_default(false)
    levi_mod("Harness example: provides a service, settings and a key", {"Harness"})
    add_files("examples/PeerAMod.cpp", "src/host/MemoryOperators.cpp")

target("ExamplePeerB")
    set_default(false)
    levi_mod("Harness example: uses ExamplePeerA", {"Harness"})
    add_files("examples/PeerBMod.cpp", "src/host/MemoryOperators.cpp")

target("KilnHarnessBridge")
    set_default(false)
    levi_mod("Connects Kiln to Harness", {"Harness"}, {"Kiln"})
    add_files("adapters/kiln_bridge/KilnHarnessBridge.cpp", "src/host/MemoryOperators.cpp")

target("LLRHarnessBridge")
    set_default(false)
    levi_mod("Harness example: follows Kiln through Harness", {"Harness"}, {"KilnHarnessBridge", "LLLayerRidge"})
    add_files("adapters/llr_bridge/LLRHarnessBridge.cpp", "src/host/MemoryOperators.cpp")

target("LHoloHarnessBridge")
    set_default(false)
    levi_mod("Connects LHolo to Harness", {"Harness"}, {"LHolo"})
    add_files("adapters/lholo_bridge/LHoloHarnessBridge.cpp", "src/host/MemoryOperators.cpp")

-- Standalone test targets (no game runtime required, warnings treated as errors)
target("HarnessBare")
    set_toolchains("clang-cl")
    set_default(false)
    set_kind("shared")
    set_basename("Harness")
    set_targetdir("build/test")
    set_exceptions("cxx")
    add_cxflags("/WX", {tools = {"clang_cl"}})
    add_files("src/core/*.cpp", "tests/TestHost.cpp")

target("PeerC")
    set_toolchains("clang-cl")
    set_default(false)
    set_kind("shared")
    set_targetdir("build/test")
    add_cxflags("/WX", {tools = {"clang_cl"}})
    add_files("tests/peer_c.c", "tests/portable_c11.c", "examples/PureCStarter.c")

target("HarnessTests")
    set_toolchains("clang-cl")
    set_default(false)
    set_kind("binary")
    set_targetdir("build/test")
    set_exceptions("cxx")
    add_cxflags("/WX", {tools = {"clang_cl"}})
    add_deps("HarnessBare", "PeerC", {inherit = false})
    add_files("tests/main.cpp")
