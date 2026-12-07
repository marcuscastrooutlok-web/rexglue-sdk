/**
 * @file        codegen/codegen_writer_test.cpp
 * @brief       Tests for content-addressed codegen output writing
 *
 * @copyright   Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *              All rights reserved.
 *
 * @license     BSD 3-Clause License
 *              See LICENSE file in the project root for full license text.
 */

#include <catch2/catch_test_macros.hpp>

#include <fmt/format.h>

#include <algorithm>
#include <array>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <regex>
#include <set>
#include <string>
#include <vector>

#include "codegen/builders/builder_context.h"

#include <ppc.h>

#include <rex/codegen/codegen_context.h>
#include <rex/codegen/codegen_writer.h>
#include <rex/codegen/ppc/branch_transfer.h>
#include <rex/codegen/test_support.h>

namespace fs = std::filesystem;
using namespace rex::codegen;

namespace {

constexpr uint32_t kBaseAddress = 0x82000000;
constexpr uint32_t kFunctionCount = 4;

// Big-endian `blr` (0x4E800020), one instruction per test function.
std::vector<uint8_t> MakeBlrBinary(uint32_t functionCount) {
  std::vector<uint8_t> data;
  data.reserve(functionCount * 4);
  for (uint32_t i = 0; i < functionCount; ++i) {
    data.insert(data.end(), {0x4E, 0x80, 0x00, 0x20});
  }
  return data;
}

/// Whole-file contents, for asserting on emitted text.
std::string ReadAll(const fs::path& path) {
  std::ifstream in(path, std::ios::binary);
  return std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
}

/// Fake module, context with a sealed function per `blr`, scratch output tree.
struct WriterFixture {
  fs::path root;
  std::vector<uint8_t> data;
  TestModule module;
  std::optional<CodegenContext> ctx;

  explicit WriterFixture(std::string_view name, uint32_t functionCount = kFunctionCount)
      : root(fs::temp_directory_path() / "rexglue_writer_test" / fs::path(name)),
        data(MakeBlrBinary(functionCount)) {
    fs::remove_all(root);
    fs::create_directories(root);

    module.Load(kBaseAddress, data.data(), data.size());

    RecompilerConfig config;
    config.projectName = "testproj";
    config.outDirectoryPath = "generated";

    ctx.emplace(CodegenContext::Create(BinaryView::fromModule(module), std::move(config)));
    ctx->setConfigDir(root);
    ctx->analysisState().format = "xex";
    ctx->analysisState().loadAddress = kBaseAddress;
    ctx->analysisState().entryPoint = kBaseAddress;
    ctx->analysisState().imageSize = static_cast<uint32_t>(data.size());

    for (uint32_t i = 0; i < functionCount; ++i) {
      uint32_t addr = kBaseAddress + i * 4;
      auto* node = ctx->graph.addFunction(addr, 4, FunctionAuthority::DISCOVERED, true);
      REQUIRE(node != nullptr);
      node->discover({{addr, 4}}, {}, {});
      node->seal();
    }
  }

  ~WriterFixture() {
    std::error_code ec;
    fs::remove_all(root, ec);
  }

  fs::path outputDir() const { return root / "generated"; }
};

// Branch at kBaseAddress targets the second instruction of the function
// beginning at kBaseAddress + 4. The target is deliberately not a function entry.
std::vector<uint8_t> MakeInteriorBranchBinary(uint32_t branchInstruction) {
  std::vector<uint8_t> data;
  auto appendBigEndian = [&data](uint32_t word) {
    data.push_back(static_cast<uint8_t>(word >> 24));
    data.push_back(static_cast<uint8_t>(word >> 16));
    data.push_back(static_cast<uint8_t>(word >> 8));
    data.push_back(static_cast<uint8_t>(word));
  };
  appendBigEndian(branchInstruction);
  appendBigEndian(0x4E800020);  // blr: entry of the second function
  appendBigEndian(0x4E800020);  // blr: interior branch destination
  return data;
}

/// Two functions: a one-instruction brancher and an 8-byte target function.
/// The branch destination is target-function-base + 4, not its entry point.
struct InteriorBranchFixture {
  fs::path root;
  std::vector<uint8_t> data;
  TestModule module;
  std::optional<CodegenContext> ctx;

  explicit InteriorBranchFixture(std::string_view name, uint32_t branchInstruction)
      : root(fs::temp_directory_path() / "rexglue_writer_test" / fs::path(name)),
        data(MakeInteriorBranchBinary(branchInstruction)) {
    fs::remove_all(root);
    fs::create_directories(root);
    module.Load(kBaseAddress, data.data(), data.size());

    RecompilerConfig config;
    config.projectName = "branchtest";
    config.outDirectoryPath = "generated";
    ctx.emplace(CodegenContext::Create(BinaryView::fromModule(module), std::move(config)));
    ctx->setConfigDir(root);
    ctx->analysisState().format = "xex";
    ctx->analysisState().loadAddress = kBaseAddress;
    ctx->analysisState().entryPoint = kBaseAddress;
    ctx->analysisState().imageSize = static_cast<uint32_t>(data.size());

    auto* brancher = ctx->graph.addFunction(kBaseAddress, 4, FunctionAuthority::DISCOVERED, true);
    REQUIRE(brancher != nullptr);
    brancher->discover({{kBaseAddress, 4}}, {}, {});
    brancher->seal();

    auto* target = ctx->graph.addFunction(kBaseAddress + 4, 8, FunctionAuthority::DISCOVERED, true);
    REQUIRE(target != nullptr);
    target->discover({{kBaseAddress + 4, 8}}, {}, {});
    target->seal();
  }

  ~InteriorBranchFixture() {
    std::error_code ec;
    fs::remove_all(root, ec);
  }

  std::string emittedCpp() const {
    std::string result;
    for (const auto& entry : fs::directory_iterator(root / "generated")) {
      if (entry.path().extension() == ".cpp")
        result += ReadAll(entry.path());
    }
    return result;
  }
};

}  // namespace

TEST_CASE("Second write with unchanged inputs writes nothing", "[codegen_writer]") {
  WriterFixture fx("unchanged");

  CodegenWriter first(*fx.ctx);
  REQUIRE(first.write(false));
  REQUIRE_FALSE(first.writtenFiles().empty());

  CodegenWriter second(*fx.ctx);
  REQUIRE(second.write(false));

  CHECK(second.writtenFiles().empty());
  CHECK(second.unchangedFiles().size() == first.writtenFiles().size());
  CHECK(second.deletedFiles().empty());
}

TEST_CASE("Unchanged files keep their modification time", "[codegen_writer]") {
  WriterFixture fx("mtime");

  CodegenWriter first(*fx.ctx);
  REQUIRE(first.write(false));

  auto probe = fx.outputDir() / "testproj_init.h";
  REQUIRE(fs::exists(probe));
  auto before = fs::last_write_time(probe);

  CodegenWriter second(*fx.ctx);
  REQUIRE(second.write(false));

  CHECK(fs::last_write_time(probe) == before);
}

TEST_CASE("Stale generated files are swept after the write", "[codegen_writer]") {
  WriterFixture fx("stale");

  CodegenWriter first(*fx.ctx);
  REQUIRE(first.write(false));

  auto orphan = fx.outputDir() / "testproj_recomp.99.cpp";
  { std::ofstream(orphan) << "// leftover\n"; }
  REQUIRE(fs::exists(orphan));

  CodegenWriter second(*fx.ctx);
  REQUIRE(second.write(false));

  CHECK_FALSE(fs::exists(orphan));
  CHECK(std::find(second.deletedFiles().begin(), second.deletedFiles().end(),
                  std::string("testproj_recomp.99.cpp")) != second.deletedFiles().end());
}

TEST_CASE("Unrelated files in the output directory survive the sweep", "[codegen_writer]") {
  WriterFixture fx("bystander");

  CodegenWriter first(*fx.ctx);
  REQUIRE(first.write(false));

  auto bystander = fx.outputDir() / "notes.txt";
  { std::ofstream(bystander) << "keep me\n"; }

  CodegenWriter second(*fx.ctx);
  REQUIRE(second.write(false));

  CHECK(fs::exists(bystander));
}

TEST_CASE("The stamp is owned by the recompiler and survives the sweep", "[codegen_writer]") {
  WriterFixture fx("stamp");

  CodegenWriter first(*fx.ctx);
  REQUIRE(first.write(false));

  auto stamp = fx.outputDir() / "codegen.stamp";
  { std::ofstream(stamp) << "{}\n"; }

  CodegenWriter second(*fx.ctx);
  REQUIRE(second.write(false));

  CHECK(fs::exists(stamp));
  CHECK(second.deletedFiles().empty());
}

TEST_CASE("A changed function rewrites only the files that differ", "[codegen_writer]") {
  WriterFixture fx("changed");

  CodegenWriter first(*fx.ctx);
  REQUIRE(first.write(false));
  auto initialCount = first.writtenFiles().size();
  REQUIRE(initialCount > 1);

  // Touches init.h, init.cpp, register.cpp and one recomp file, not sources.cmake.
  fx.ctx->graph.setFunctionName(kBaseAddress + 4, "renamed_function");

  CodegenWriter second(*fx.ctx);
  REQUIRE(second.write(false));

  CHECK_FALSE(second.writtenFiles().empty());
  CHECK(second.writtenFiles().size() < initialCount);
  CHECK(std::find(second.writtenFiles().begin(), second.writtenFiles().end(),
                  std::string("sources.cmake")) == second.writtenFiles().end());
}

TEST_CASE("Recomp files are stable when one function's size changes", "[codegen_writer]") {
  WriterFixture fx("partition", 8);

  CodegenWriter first(*fx.ctx);
  REQUIRE(first.write(false));

  fx.ctx->graph.setFunctionName(kBaseAddress, "a_considerably_longer_function_name");

  CodegenWriter second(*fx.ctx);
  REQUIRE(second.write(false));

  size_t rewrittenRecompFiles = 0;
  for (const auto& name : second.writtenFiles()) {
    if (name.find("_recomp.") != std::string::npos)
      ++rewrittenRecompFiles;
  }
  CHECK(rewrittenRecompFiles <= 1);
  CHECK(fs::exists(fx.outputDir() / "codegen.partition.json"));
}

TEST_CASE("Every name a recomp file calls is declared in its header", "[codegen_writer]") {
  WriterFixture fx("declarations", 8);

  CodegenWriter writer(*fx.ctx);
  REQUIRE(writer.write(false));

  static const std::regex callRe(R"(\b([A-Za-z_][A-Za-z0-9_]*)\(ctx, base\))");
  static const std::regex declRe(R"(DECLARE_REX_FUNC\(([A-Za-z_][A-Za-z0-9_]*)\))");

  for (const auto& entry : fs::directory_iterator(fx.outputDir())) {
    auto name = entry.path().filename().string();
    if (name.find("_recomp.") == std::string::npos)
      continue;

    auto index = name.substr(name.find("_recomp.") + 8);
    index = index.substr(0, index.find('.'));
    auto header = fx.outputDir() / fmt::format("testproj_funcs.{}.h", index);
    REQUIRE(fs::exists(header));

    std::string body = ReadAll(entry.path());
    std::string decls = ReadAll(header);

    std::set<std::string> declared;
    for (std::sregex_iterator it(decls.begin(), decls.end(), declRe), end; it != end; ++it) {
      declared.insert((*it)[1].str());
    }

    // A call may precede its own definition, so being defined here is no excuse.
    for (std::sregex_iterator it(body.begin(), body.end(), callRe), end; it != end; ++it) {
      auto called = (*it)[1].str();
      INFO("file " << name << " calls " << called << " with no declaration");
      CHECK(declared.contains(called));
    }
  }
}

TEST_CASE("Unconditional branch to another function's interior is currently unresolved",
          "[codegen_writer][ppc_branch]") {
  // b +8: from 0x82000000 to 0x82000008, the second instruction of
  // the function whose entry is 0x82000004. LK=0, so this is not a call.
  InteriorBranchFixture fx("interior_b", 0x48000008);
  CodegenWriter writer(*fx.ctx);
  REQUIRE(writer.write(true));

  const auto cpp = fx.emittedCpp();
  CHECK(cpp.find("Unresolved call from 0x82000000 to 0x82000008") != std::string::npos);
}

TEST_CASE("Conditional branch to another function's interior is currently unresolved",
          "[codegen_writer][ppc_branch]") {
  // beq +8: same interior destination, conditional on CR0.EQ, with LK=0.
  InteriorBranchFixture fx("interior_bc", 0x40820008);
  CodegenWriter writer(*fx.ctx);
  REQUIRE(writer.write(true));

  const auto cpp = fx.emittedCpp();
  CHECK(cpp.find("Unresolved branch from 0x82000000 to 0x82000008") != std::string::npos);
}

TEST_CASE("PPC branch transfer model preserves b and bc semantics",
          "[ppc_branch][branch_transfer]") {
  using rex::codegen::ppc::EvaluateBranchTransfer;

  SECTION("b with LK=0 transfers to the interior PC without changing LR") {
    constexpr uint32_t cia = 0x82000000;
    constexpr uint32_t interiorTarget = 0x82000008;
    constexpr auto transfer = EvaluateBranchTransfer(cia, interiorTarget, false, false, true);
    CHECK(transfer.nextPc == interiorTarget);
    CHECK_FALSE(transfer.writesLr);
  }

  SECTION("untaken bc with LK=0 continues at CIA+4 and preserves LR") {
    constexpr uint32_t cia = 0x82000000;
    constexpr auto transfer = EvaluateBranchTransfer(cia, 0x82000008, false, true, false);
    CHECK(transfer.nextPc == cia + 4);
    CHECK_FALSE(transfer.writesLr);
  }

  SECTION("taken bc with LK=0 transfers to the interior PC") {
    constexpr uint32_t target = 0x82000008;
    constexpr auto transfer = EvaluateBranchTransfer(0x82000000, target, false, true, true);
    CHECK(transfer.nextPc == target);
    CHECK_FALSE(transfer.writesLr);
  }

  SECTION("bc with LK=1 updates LR even when the condition is not taken") {
    constexpr uint32_t cia = 0x82000000;
    constexpr auto transfer = EvaluateBranchTransfer(cia, 0x82000008, true, true, false);
    CHECK(transfer.nextPc == cia + 4);
    CHECK(transfer.writesLr);
    CHECK(transfer.lrValue == cia + 4);
  }
}


TEST_CASE("Builder register accessors honor context-backed register mode",
          "[codegen][context_backed_registers]") {
  WriterFixture fx("context_backed_registers", 1);

  auto& config = fx.ctx->Config();
  config.nonArgumentRegistersAsLocalVariables = true;
  config.nonVolatileRegistersAsLocalVariables = true;
  config.crRegistersAsLocalVariables = true;
  config.ctrAsLocalVariable = true;
  config.xerAsLocalVariable = true;
  config.reservedRegisterAsLocalVariable = true;

  const auto* node = fx.ctx->graph.getFunction(kBaseAddress);
  REQUIRE(node != nullptr);

  ppc_insn insn{};
  std::string output;
  RecompilerLocalVariables locals{};
  CSRState csrState = CSRState::Unknown;

  SECTION("legacy mode keeps configured architectural registers local") {
    EmitContext emitCtx{fx.ctx->binary(), config, fx.ctx->graph};
    BuilderContext builder{output, emitCtx, *node, insn, kBaseAddress, nullptr, locals, csrState};

    CHECK(builder.r(14) == "r14");
    CHECK(builder.f(14) == "f14");
    CHECK(builder.v(14) == "v14");
    CHECK(builder.cr(0) == "cr0");
    CHECK(std::string(builder.ctr()) == "ctr");
    CHECK(std::string(builder.xer()) == "xer");
    CHECK(std::string(builder.reserved()) == "reserved");

    CHECK(locals.r[14]);
    CHECK(locals.f[14]);
    CHECK(locals.v[14]);
    CHECK(locals.cr[0]);
    CHECK(locals.ctr);
    CHECK(locals.xer);
    CHECK(locals.reserved);
  }

  SECTION("context-backed mode keeps architectural registers in PPCContext") {
    EmitContext emitCtx{fx.ctx->binary(), config, fx.ctx->graph};
    emitCtx.contextBackedRegisters = true;
    BuilderContext builder{output, emitCtx, *node, insn, kBaseAddress, nullptr, locals, csrState};

    CHECK(builder.r(14) == "ctx.r14");
    CHECK(builder.f(14) == "ctx.f14");
    CHECK(builder.v(14) == "ctx.v14");
    CHECK(builder.cr(0) == "ctx.cr0");
    CHECK(std::string(builder.ctr()) == "ctx.ctr");
    CHECK(std::string(builder.xer()) == "ctx.xer");
    CHECK(std::string(builder.reserved()) == "ctx.reserved");

    CHECK_FALSE(locals.r[14]);
    CHECK_FALSE(locals.f[14]);
    CHECK_FALSE(locals.v[14]);
    CHECK_FALSE(locals.cr[0]);
    CHECK_FALSE(locals.ctr);
    CHECK_FALSE(locals.xer);
    CHECK_FALSE(locals.reserved);

    CHECK(std::string(builder.temp()) == "temp");
    CHECK(std::string(builder.v_temp()) == "vTemp");
    CHECK(std::string(builder.env()) == "env");
    CHECK(std::string(builder.ea()) == "ea");
    CHECK(locals.temp);
    CHECK(locals.v_temp);
    CHECK(locals.env);
    CHECK(locals.ea);
  }
}
