// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Tuncay Gafarli
//
// This file is part of the Vyne compiler.
//
// Vyne is free software: you can redistribute it and/or modify it under
// the terms of the GNU Affero General Public License as published by the
// Free Software Foundation, version 3.
//
// Vyne is distributed in the hope that it will be useful, but WITHOUT
// ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or
// FITNESS FOR A PARTICULAR PURPOSE. See the GNU Affero General Public
// License for more details.
//
// You should have received a copy of the GNU Affero General Public License
// along with Vyne. If not, see <https://www.gnu.org/licenses/>.

#include "detail/codegen_helpers.h"
#include <optional>
#include <stdexcept>

// Method calls, including specialized collection and native methods.
// Keep expressions that emit statements in evaluation order; see README.md.
//
// ============================================================
// Dispatch chain
// ------------------------------------------------------------
// MethodCallNode::getCExpr is a linear chain of `tryEmit*` handlers.
// Each returns std::nullopt when its category does not match, so the
// caller falls through to the next. The order below mirrors the
// original single-function version and is load-bearing:
//
//   1. native module            (vmath.sqrt, vcore.now, ...)
//   2. interface constructor    (a.b.Ctor(...))
//   3. group call               (vlin.add(a, b), vml.dense(...))
//   4. byte_at                  (str.byte_at(i))
//   5. scratch methods          (sum, mean, min, max, size, length,
//                                fill, copy_to — shaped arrays only)
//   6. typed-array fast path    (push, size, length on Array<T>)
//   7. boxed receiver bind      (single alloc for everything below)
//   8. built-in array methods   (pop, sort, delete, clear, ...)
//   9. string methods           (substr, find, uppercase, ...)
//  10. struct field list        (.fields)
//  11. map methods              (has, keys, values, set)
//  12. user-defined struct      (last resort)
//
// The receiver's C expression is evaluated exactly once, before step 4,
// and passed to every subsequent handler. Argument evaluation inside a
// handler follows source order, after the receiver.
// ============================================================

namespace {

// ----------------------------------------------------------------
// Small shared helpers
// ----------------------------------------------------------------

// Receiver's dotted path ("vmath", "vlinalg.Types", or a bare name).
// Empty for receivers that aren't a Variable or MemberAccess.
std::string receiverPath(const ASTNode* receiver) {
    if (!receiver)
        return "";
    if (receiver->type() == NodeType::VARIABLE) {
        return static_cast<const VariableNode*>(receiver)->getOriginalName();
    }
    if (receiver->type() == NodeType::MEMBER_ACCESS) {
        return static_cast<const MemberAccessNode*>(receiver)->getFullPath();
    }
    return "";
}

// True when the receiver names a variable the emitter has registered
// as a user-defined struct/interface. Used so a struct method named
// `size`/`length` wins over the built-in `vyne_get_sizeof` fallback.
bool receiverNamesStruct(C_Emitter& e, const ASTNode* receiver) {
    if (!receiver || receiver->type() != NodeType::VARIABLE)
        return false;

    auto* var = static_cast<const VariableNode*>(receiver);
    std::string recvName = var->getOriginalName();
    std::string prefix = e.getActiveFunctionPrefix();
    std::string lookupKey =
        prefix.empty() ? ("v_" + recvName) : ("v_" + prefix + "_" + recvName);

    const std::string* typeName = e.lookupLocalStructType(lookupKey);
    if (!typeName)
        typeName = e.lookupGlobalStructType("v_" + recvName);
    if (!typeName)
        return false;

    return *typeName != "String" && *typeName != "Int64" &&
           *typeName != "Float64" && *typeName != "Bool" &&
           *typeName != "Array" && *typeName != "Map" && *typeName != "Null";
}

// ----------------------------------------------------------------
// 1. Native module dispatch
// ----------------------------------------------------------------
std::optional<std::string> tryEmitNativeModuleMethod(
    C_Emitter& e,
    const MethodCallNode& node,
    const std::string& recvPath
) {
    if (node.getReceiver()->type() != NodeType::VARIABLE)
        return std::nullopt;

    if (e.resolveNativeModule(recvPath) == "vraylib") {
        if (e.isEmbeddedTarget())
            throw std::runtime_error("Compile Error (VNE-079): vraylib requires a compiled desktop target.");
        if (const char* reason = vraylibUnavailable(node.getMethodName()))
            throw std::runtime_error("Compile Error (VNE-079): vraylib." + node.getMethodName() + ": " + reason);
        if (!e.findNative(recvPath, node.getMethodName()))
            return std::nullopt; // Typed facade helpers are ordinary Vyne functions.
        registerRaylibFields(e);
    }

    const NativeMapEntry* entry = e.findNative(recvPath, node.getMethodName());
    if (!entry) {
        if (e.resolveNativeModule(recvPath) == "vplot" && node.getMethodName() == "display_surface" && !e.isESP32Target())
            throw std::runtime_error("Compile Error (VNE-079): vplot.display_surface requires the ESP32 target.");
        if (e.resolveNativeModule(recvPath) == "vplot" && node.getMethodName().rfind("show_",0)==0 && !e.isESP32Target())
            throw std::runtime_error("Compile Error (VNE-079): vplot.show_* requires ESP32; use vplot.save_* for image output.");
        // An embedded native module is a closed surface: a member that is
        // not in the target table is a source error, not a user function
        // to be resolved later. This is what makes eeprom_* on ESP32 fail
        // with a clear Vyne diagnostic instead of a C/link error.
        if (e.isEmbeddedTarget() &&
            (e.resolveNativeModule(recvPath) == "arduino" || e.resolveNativeModule(recvPath) == "esp32" || e.resolveNativeModule(recvPath) == "vplot")) {
            throw std::runtime_error(
                "Compile Error (VNE-079): '" + node.getMethodName() +
                "' is not defined for the " +
                (e.isESP32Target() ? "ESP32" : "AVR") +
                " target in native module '" + recvPath + "' (line " +
                std::to_string(node.lineNumber) + ")."
            );
        }
        return std::nullopt;
    }
    if (entry->arity >= 0 && node.getArguments().size() != static_cast<size_t>(entry->arity))
        throw std::runtime_error("Compile Error (VNE-079): " + recvPath + "." + node.getMethodName() +
                                 " expects " + std::to_string(entry->arity) + " arguments.");

    // Track optional runtime features so finalize() can emit the
    // VYNE_USE_<FEATURE> defines before including the embedded runtime.
    // A sketch that never touches these names does not pull in Wire/SPI/
    // WiFi/display stacks. Key on the resolved C symbol rather than the
    // receiver path so `use native arduino as x;` aliases are covered too.
    const std::string cname(entry->cName);
    if (cname.rfind("vplot_", 0) == 0) {
        e.noteEmbeddedFeature("plot");
        if (cname == "vplot_display_surface" || cname == "vplot_show" || cname == "vplot_output_surface" ||
            cname == "vplot_live_chart" || cname == "vplot_push" || cname == "vplot_push_xy" || cname.rfind("vplot_show_",0)==0) {
            e.noteEmbeddedFeature("plot_display");
            e.noteEmbeddedFeature("display");
        }
    }
    if (cname.rfind("arduino_i2c_", 0) == 0)
        e.noteEmbeddedFeature("i2c");
    else if (cname.rfind("arduino_spi_", 0) == 0)
        e.noteEmbeddedFeature("spi");
    else if (cname.rfind("esp32_wifi_sniff_", 0) == 0) {
        e.noteEmbeddedFeature("wifi");
        e.noteEmbeddedFeature("wifi_sniff");
    }
    else if (cname.rfind("esp32_wifi_", 0) == 0)
        e.noteEmbeddedFeature("wifi");
    else if (cname.rfind("esp32_nvs_", 0) == 0)
        e.noteEmbeddedFeature("nvs");
    else if (cname.rfind("esp32_display_", 0) == 0)
        e.noteEmbeddedFeature("display");
    else if (cname.rfind("esp32_touch_screen_", 0) == 0)
        e.noteEmbeddedFeature("touch");
    else if (cname.rfind("esp32_imu_", 0) == 0)
        e.noteEmbeddedFeature("imu");
    else if (cname.rfind("esp32_power_", 0) == 0)
        e.noteEmbeddedFeature("power");
    else if (cname.rfind("arduino_realtime_", 0) == 0)
        e.noteEmbeddedFeature("realtime");
    else if (cname.rfind("vyne_contract_", 0) == 0)
        e.noteEmbeddedFeature("contracts");

    // Auto-include the module's runtime header for every native call
    // resolved through this dispatcher. `addInclude` is idempotent —
    // includeSet dedupes — so the cost is one set-lookup per call.
    // This means a bare `vcore.now()` lowers correctly without an
    // explicit `use native vcore;` at the source level, matching the
    // interpreter's resolution rules.
    {
        std::filesystem::path moduleBase =
            std::filesystem::path(FileUtils::getExeDir()) / "vyne" / "runtime" /
            "modules";
        e.addInclude((moduleBase / (e.resolveNativeModule(recvPath) + ".h")).string());
        if (cname.rfind("vplot_save",0)==0)e.addInclude((moduleBase / "vplot_export.h").string());
    }

    // Zero-arg getter: `vmath.pi()` -> "vmath_pi()".
    if (entry->isProperty)
        return std::string(entry->cName);

    const auto& args = node.getArguments();

    // 0-arg call with a dedicated 0-arg runtime variant. Fires before
    // the boxed-arg path so `vmath.random_float()` selects the unit
    // overload instead of emitting a zero-argument call to the 2-arg
    // symbol.
    std::string resTemp = e.newTemp("n_ret");
    if (args.empty() && entry->nativeZero) {
        // Materialize the call even when its result is discarded. Returning
        // only an expression drops side effects in expression statements
        // (notably display_init() and random-number state advancement).
        e.emit("VyneValue " + resTemp + " = " + entry->nativeZero + "();");
        return resTemp;
    }

    // Variadic: (argc, argv).
    if (entry->usesArgv) {
        int n = (int)args.size();
        std::string argArr = e.newTemp("n_args");
        e.emit(
            "VyneValue* " + argArr +
            " = (VyneValue*)arena_alloc(sizeof(VyneValue) * " +
            std::to_string(n > 0 ? n : 1) + ");"
        );
        for (int i = 0; i < n; ++i) {
            e.emit(
                argArr + "[" + std::to_string(i) +
                "] = " + e.boxAny(args[i]->getCExpr(e)) + ";"
            );
        }
        e.emit(
            "VyneValue " + resTemp + " = " + entry->cName + "(" +
            std::to_string(n) + ", " + argArr + ");"
        );
        return resTemp;
    }

    // M5: unboxed _f64 variant when every arg is a provable double.
    if (entry->nativeF64 && !args.empty()) {
        bool allF64 = true;
        for (const auto& a : args) {
            std::string raw = a->getCExpr(e);
            const CType* ct = e.exprNativeType(raw);
            if (!ct || ct->kind != CType::Kind::Float64) {
                allF64 = false;
                break;
            }
        }
        if (allF64) {
            std::string argStr;
            for (size_t i = 0; i < args.size(); ++i) {
                if (i > 0)
                    argStr += ", ";
                argStr += args[i]->getCExpr(e);
            }
            e.emit(
                "double " + resTemp + " = " + entry->nativeF64 + "(" + argStr +
                ");"
            );
            e.declareNativeTemp(resTemp, CType::fromKind(CType::Kind::Float64));
            return resTemp;
        }
    }

    // Fixed arity.
    std::string argStr;
    for (size_t i = 0; i < args.size(); ++i) {
        if (i > 0)
            argStr += ", ";
        argStr += e.boxAny(args[i]->getCExpr(e));
    }
    e.emit("VyneValue " + resTemp + " = " + entry->cName + "(" + argStr + ");");
    return resTemp;
}

// ----------------------------------------------------------------
// 2. Interface constructor via a dotted path
// ----------------------------------------------------------------
std::optional<std::string> tryEmitInterfaceConstructor(
    C_Emitter& e,
    const MethodCallNode& node,
    const std::string& recvPath
) {
    if (recvPath.empty())
        return std::nullopt;

    // Full path, then progressively shorter suffixes, then bare name.
    std::vector<std::string> candidates;
    candidates.push_back(recvPath);
    {
        std::string tmp = recvPath;
        size_t dot;
        while ((dot = tmp.find('.')) != std::string::npos) {
            tmp = tmp.substr(dot + 1);
            candidates.push_back(tmp);
        }
    }
    candidates.push_back("");

    const std::string& methodName = node.getMethodName();
    const auto& args = node.getArguments();

    for (const auto& base : candidates) {
        std::string dotted =
            base.empty() ? methodName : (base + "." + methodName);
        std::string mangled =
            base.empty() ? methodName : (base + "_" + methodName);
        std::replace(mangled.begin(), mangled.end(), '.', '_');

        if (!e.isInterface(dotted) && !e.isInterface(mangled))
            continue;

        // The name the caller wrote is not necessarily the name the
        // interface was emitted under. `vchem.Graph` and `Graph` both
        // reference the same interface, whose C constructor might be
        // `struct_vchem_Types_Graph`. Ask the emitter for the suffix it
        // recorded, and fall back to the local mangle only when nothing
        // is registered (in which case the call was against an interface
        // declared under exactly this spelling).
        const std::string* ctorSuffixPtr = e.getInterfaceCtor(dotted);
        if (!ctorSuffixPtr)
            ctorSuffixPtr = e.getInterfaceCtor(mangled);
        std::string ctorSuffix = ctorSuffixPtr ? *ctorSuffixPtr : mangled;

        const std::vector<std::string>* defaults =
            e.getInterfaceDefaults(dotted);
        if (!defaults)
            defaults = e.getInterfaceDefaults(mangled);
        if (!defaults)
            defaults = e.getInterfaceDefaults(methodName);
        std::vector<std::string> argStrs;
        argStrs.reserve(args.size());
        for (const auto& a : args)
            argStrs.push_back(e.boxAny(a->getCExpr(e)));
        if (defaults) {
            for (size_t i = argStrs.size(); i < defaults->size(); ++i) {
                argStrs.push_back((*defaults)[i]);
            }
        }

        std::string directArgs;
        for (size_t i = 0; i < argStrs.size(); ++i) {
            if (i > 0)
                directArgs += ", ";
            directArgs += argStrs[i];
        }

        std::string resTemp = e.newTemp("g_iface");
        e.emit(
            "VyneValue " + resTemp + " = struct_" + ctorSuffix + "(" +
            directArgs + ");"
        );
        return resTemp;
    }
    return std::nullopt;
}

// ----------------------------------------------------------------
// 3. Group call
// ----------------------------------------------------------------
std::optional<std::string> tryEmitGroupMethod(
    C_Emitter& e,
    const MethodCallNode& node,
    const std::string& recvPath
) {
    if (recvPath.empty() || !e.isGroup(recvPath))
        return std::nullopt;

    const std::string& methodName = node.getMethodName();
    const auto& args = node.getArguments();

    if (auto blas = tryEmitBlasCall(e, recvPath, methodName, args)) {
        return *blas;
    }

    // Argument expressions are evaluated once and reused by the native
    // dispatcher and the boxed fallback.
    std::vector<ASTNode*> orderedArgs;
    orderedArgs.reserve(args.size());
    for (const auto& a : args)
        orderedArgs.push_back(a.get());

    std::vector<std::string> argCExprs;
    std::vector<VType> argVTypes;
    std::vector<const CType*> argCTypes;
    argCExprs.reserve(orderedArgs.size());
    argVTypes.reserve(orderedArgs.size());
    argCTypes.reserve(orderedArgs.size());

    for (auto* a : orderedArgs) {
        std::string s = a->getCExpr(e);
        const CType* fullCt = e.lookupType(s);
        const CType* primCt = e.exprNativeType(s);
        VType t = primCt ? primCt->toVType() : a->getStaticType();
        argCExprs.push_back(std::move(s));
        argVTypes.push_back(t);
        argCTypes.push_back(fullCt);
    }

    std::string gMethodName = recvPath + "_" + methodName;
    std::replace(gMethodName.begin(), gMethodName.end(), '.', '_');

    if (auto native = tryEmitNativeCall(
            e,
            gMethodName,
            methodName,
            orderedArgs,
            argCExprs,
            argVTypes,
            argCTypes
        )) {
        return *native;
    }

    // Boxed fallback.
    int argSize = (int)orderedArgs.size();
    std::string argArr = e.newTemp("g_args");
    if (argSize > 0) {
        e.emit(
            "VyneValue* " + argArr +
            " = (VyneValue*)arena_alloc(sizeof(VyneValue) * " +
            std::to_string(argSize) + ");"
        );
        for (int i = 0; i < argSize; ++i) {
            e.emit(
                argArr + "[" + std::to_string(i) +
                "] = " + e.boxAny(argCExprs[i]) + ";"
            );
        }
    } else {
        e.emit("VyneValue* " + argArr + " = NULL;");
    }

    std::string resTemp = e.newTemp("g_ret");
    e.emit(
        "VyneValue " + resTemp + " = fn_" + gMethodName + "(" +
        std::to_string(argSize) + ", " + argArr + ");"
    );
    return resTemp;
}

// ----------------------------------------------------------------
// 4. str.byte_at(i) -> Int64
// ----------------------------------------------------------------
std::optional<std::string> tryEmitByteAt(
    C_Emitter& e,
    const MethodCallNode& node,
    const std::string& recvRaw
) {
    if (node.getMethodName() != "byte_at")
        return std::nullopt;

    const auto& args = node.getArguments();
    if (args.size() != 1) {
        throw std::runtime_error(
            "Compile Error: byte_at() requires exactly 1 argument (line " +
            std::to_string(node.lineNumber) + ")"
        );
    }

    // Bind the receiver once so the tag check and the pointer read see
    // the same value, even when the receiver is a compound expression.
    std::string recvTmp = e.newTemp("brecv");
    e.emit("VyneValue " + recvTmp + " = " + e.boxAny(recvRaw) + ";");

    std::string rawIdx = args[0]->getCExpr(e);
    std::string idx = coerceToNative(e, args[0].get(), rawIdx, VType::Int64);

    std::string temp = e.newTemp("byte");
    e.emit(
        "int64_t " + temp + " = (" + recvTmp +
        ".type == V_STRING) "
        "? (int64_t)(unsigned char)(" +
        recvTmp + ".as.str[" + idx +
        "]) "
        ": 0;"
    );
    e.declareNativeTemp(temp, CType::fromKind(CType::Kind::Int64));
    return temp;
}

// ----------------------------------------------------------------
// 5. Scratch reductions and bulk operations
//
// Fires when the receiver's CType is a shaped Array — either a
// static-shape scratch (`hasShape()` true) or a runtime-dim scratch
// (`lookupScratchRuntimeDims` non-null; `hasShape()` is deliberately
// false for these so `numElements()` doesn't lie about a runtime
// size). Shaped arrays live as raw C arrays on the stack, not as
// VyneArray_* containers, so every method here lowers to a plain
// loop over the flat buffer.
//
// All reductions are pure: no boxing, no arena traffic, no cross-TU
// calls. GCC unrolls and, for Int64, vectorizes the reduction
// automatically. For Float64 the emitted code is scalar unless the
// build enables `-ffast-math` — matching the paper's baseline.
//
// Methods:
//   .sum()            → T        element-kind preserving
//   .mean()           → Float64  sum / count
//   .min() / .max()   → T        runtime-guarded against N == 0
//   .fill(value)      → null     in-place write
//   .copy_to(dest)    → null     memcpy into a pre-sized Array<T>
//   .size() / .length() → Int64  the flat element count
//
// `fill` and `copy_to` return null rather than the receiver. Unlike
// `push`, chaining them (`x.fill(0).sum()`) is not worth supporting:
// the boxed fallback cannot box a `double v_x[N]` via
// `vyne_array_f64_to_value(&v_x)`, so `y := x.fill(0)` would emit
// invalid C. Making them statement-shaped prevents that class of
// misuse at the source level.
// ----------------------------------------------------------------

std::optional<std::string> tryEmitScratchMethod(
    C_Emitter& e,
    const MethodCallNode& node,
    const std::string& recvRaw
) {
    const CType* rt = e.lookupType(recvRaw);
    if (!rt || rt->kind != CType::Kind::Array || rt->args.empty())
        return std::nullopt;

    const std::vector<std::string>* runtimeDims =
        e.lookupScratchRuntimeDims(recvRaw);
    const bool isScratch = rt->hasShape() || (runtimeDims != nullptr);
    if (!isScratch)
        return std::nullopt;

    const VType elem = rt->args[0].toVType();
    if (elem != VType::Float64 && elem != VType::Int64)
        return std::nullopt;

    const std::string& methodName = node.getMethodName();
    const auto& args = node.getArguments();

    // Element count as a C expression. Static shape → literal; runtime
    // → a product of the dim temps, materialised exactly once so the
    // loop header, the mean divisor, and the copy_to size check all
    // read the same value. Both cases collapse into a single name.
    std::string nExpr;
    if (runtimeDims) {
        if (runtimeDims->empty())
            return std::nullopt;
        nExpr = e.newTemp("n");
        std::string product;
        for (size_t i = 0; i < runtimeDims->size(); ++i) {
            if (i)
                product += " * ";
            product += "(" + (*runtimeDims)[i] + ")";
        }
        e.emit("int64_t " + nExpr + " = " + product + ";");
    } else {
        nExpr = std::to_string(rt->numElements());
    }

    const char* cElem = (elem == VType::Float64) ? "double" : "int64_t";

    // --- .sum() ----------------------------------------------------
    if (methodName == "sum") {
        if (!args.empty()) {
            throw std::runtime_error(
                "Compile Error: scratch.sum() takes no arguments "
                "(line " +
                std::to_string(node.lineNumber) + ")."
            );
        }
        std::string acc = e.newTemp("sum");
        std::string k = e.newTemp("k");
        e.emit(std::string(cElem) + " " + acc + " = 0;");
        e.emitBlockOpen(
            "for (int64_t " + k + " = 0; " + k + " < " + nExpr + "; ++" + k +
            ") {"
        );
        e.emit(acc + " += " + recvRaw + "[" + k + "];");
        e.emitBlockClose();
        e.declareNativeTemp(acc, CType::fromVType(elem));
        return acc;
    }

    // --- .mean() ---------------------------------------------------
    if (methodName == "mean") {
        if (!args.empty()) {
            throw std::runtime_error(
                "Compile Error: scratch.mean() takes no arguments "
                "(line " +
                std::to_string(node.lineNumber) + ")."
            );
        }
        std::string acc = e.newTemp("mean_acc");
        std::string k = e.newTemp("k");
        std::string result = e.newTemp("mean");
        e.emit("double " + acc + " = 0.0;");
        e.emitBlockOpen(
            "for (int64_t " + k + " = 0; " + k + " < " + nExpr + "; ++" + k +
            ") {"
        );
        e.emit(acc + " += (double)(" + recvRaw + "[" + k + "]);");
        e.emitBlockClose();
        e.emit(
            "double " + result + " = " + acc + " / (double)(" + nExpr + ");"
        );
        e.declareNativeTemp(result, CType::fromVType(VType::Float64));
        return result;
    }

    // --- .min() / .max() -------------------------------------------
    if (methodName == "min" || methodName == "max") {
        if (!args.empty()) {
            throw std::runtime_error(
                "Compile Error: scratch." + methodName +
                "() takes no "
                "arguments (line " +
                std::to_string(node.lineNumber) + ")."
            );
        }
        const bool isMin = (methodName == "min");
        std::string result = e.newTemp(methodName);
        std::string k = e.newTemp("k");
        // Runtime-dim scratch whose dims multiply to 0 would read
        // out of bounds at [0]. Guard at runtime. For static-shape
        // scratch, nExpr is a literal > 0 and the branch folds away.
        e.emit("if (" + nExpr + " <= 0) {");
        e.emit(
            "    fprintf(stderr, \"Runtime error: scratch." + methodName +
            "() on empty array at line " + std::to_string(node.lineNumber) +
            "\\n\"); exit(1);"
        );
        e.emit("}");
        e.emit(std::string(cElem) + " " + result + " = " + recvRaw + "[0];");
        e.emitBlockOpen(
            "for (int64_t " + k + " = 1; " + k + " < " + nExpr + "; ++" + k +
            ") {"
        );
        const char* op = isMin ? "<" : ">";
        e.emit(
            "if (" + recvRaw + "[" + k + "] " + op + " " + result + ") " +
            result + " = " + recvRaw + "[" + k + "];"
        );
        e.emitBlockClose();
        e.declareNativeTemp(result, CType::fromVType(elem));
        return result;
    }

    // --- .size() / .length() ---------------------------------------
    if (methodName == "size" || methodName == "length") {
        if (!args.empty()) {
            throw std::runtime_error(
                "Compile Error: scratch." + methodName +
                "() takes no "
                "arguments (line " +
                std::to_string(node.lineNumber) + ")."
            );
        }
        std::string result = e.newTemp("scratch_size");
        e.emit("int64_t " + result + " = " + nExpr + ";");
        e.declareNativeTemp(result, CType::fromVType(VType::Int64));
        return result;
    }

    // --- .fill(value) ----------------------------------------------
    if (methodName == "fill") {
        if (args.size() != 1) {
            throw std::runtime_error(
                "Compile Error: scratch.fill(value) takes exactly 1 "
                "argument (line " +
                std::to_string(node.lineNumber) + ")."
            );
        }
        std::string rawVal = args[0]->getCExpr(e);
        std::string val = coerceToNative(e, args[0].get(), rawVal, elem);
        std::string k = e.newTemp("k");
        e.emitBlockOpen(
            "for (int64_t " + k + " = 0; " + k + " < " + nExpr + "; ++" + k +
            ") {"
        );
        e.emit(recvRaw + "[" + k + "] = " + val + ";");
        e.emitBlockClose();
        return "vyne_null()";
    }

    // --- .copy_to(dest) --------------------------------------------
    if (methodName == "copy_to") {
        if (args.size() != 1) {
            throw std::runtime_error(
                "Compile Error: scratch.copy_to(dest) takes exactly 1 "
                "argument (line " +
                std::to_string(node.lineNumber) + ")."
            );
        }
        std::string dest = args[0]->getCExpr(e);
        const CType* dt = e.lookupType(dest);
        const bool destIsArray =
            dt && dt->kind == CType::Kind::Array && !dt->args.empty();
        const bool destElemMatches =
            destIsArray && dt->args[0].toVType() == elem;
        const bool destIsScratch =
            dt &&
            (dt->hasShape() || e.lookupScratchRuntimeDims(dest) != nullptr);
        if (!destIsArray || !destElemMatches || destIsScratch) {
            throw std::runtime_error(
                "Compile Error: scratch.copy_to(dest) requires 'dest' to be "
                "a sized Array<" +
                VTypeToString(elem) +
                "> "
                "(line " +
                std::to_string(node.lineNumber) + ")."
            );
        }
        // Pre-sized contract: dest must already hold at least N
        // populated slots. `place_all(0.0, n)` or a create-with-capacity
        // call is the caller's responsibility — copy_to is the
        // non-allocating path and must not resize.
        e.emit("if (" + dest + ".size < (int64_t)(" + nExpr + ")) {");
        e.emit(
            "    fprintf(stderr, \"Runtime error: scratch.copy_to "
            "destination too small (%lld < %lld) at line " +
            std::to_string(node.lineNumber) + "\\n\", (long long)" + dest +
            ".size, (long long)(" + nExpr + "));"
        );
        e.emit("    exit(1);");
        e.emit("}");
        e.emit(
            "memcpy(" + dest + ".data, " + recvRaw + ", (size_t)(" + nExpr +
            ") * sizeof(" + cElem + "));"
        );
        return "vyne_null()";
    }

    // Unrecognised method. Failing loudly here is better than letting
    // the chain fall through to the boxed receiver bind: that path
    // emits `vyne_array_f64_to_value(&v_x)` for `double v_x[N]`, which
    // is a C-level type error the user cannot act on.
    throw std::runtime_error(
        "Compile Error: scratch." + methodName +
        "() is not a supported method on a shaped array (line " +
        std::to_string(node.lineNumber) +
        ").\n"
        "  Supported: sum, mean, min, max, size, length, fill, copy_to."
    );
}

// ----------------------------------------------------------------
// 6. Typed-array fast path: push, size, length
//
// Fires only when the receiver's CType is Array<Float64> or Array<Int64>.
// A bare `Array`, String, Map, or user-defined struct falls through to
// the boxed handlers below.
//
// `push` handles both branches here — the boxed fallback uses its own
// temp name and binds a fresh boxed receiver, matching the original
// code's ordering (the shared `recv` bind has not run yet).
// ----------------------------------------------------------------
std::optional<std::string> tryEmitTypedArrayMethod(
    C_Emitter& e,
    const MethodCallNode& node,
    const std::string& recvRaw
) {
    const std::string& methodName = node.getMethodName();
    const auto& args = node.getArguments();
    const CType* rt = e.lookupType(recvRaw);

    // Shaped (scratch) arrays are raw C arrays on the stack — `double
    // v_x[N];` — not VyneArray_* containers. `tryEmitScratchMethod`
    // owns every method on them. Guard defensively here even though
    // the dispatch chain already fires the scratch handler first, so
    // a future reorder cannot re-introduce the `vyne_array_f64_push(&v_x, …)`
    // mis-lowering this handler used to emit.
    if (rt && rt->kind == CType::Kind::Array && !rt->args.empty() &&
        (rt->hasShape() || e.lookupScratchRuntimeDims(recvRaw) != nullptr)) {
        return std::nullopt;
    }

    // A RawArrayPtr receiver is the unboxed parameter representation
    // (`double* __restrict__`) inside a native variant. It carries no
    // container, but the native signature carries a hidden companion
    // length parameter per array argument. `.size()` / `.length()`
    // lower to that value; anything else (push/pop/sort/...) still
    // cannot be lowered and is a compiler-gate bug.
    if (rt && rt->kind == CType::Kind::RawArrayPtr) {
        if (methodName == "size" || methodName == "length") {
            if (!args.empty()) {
                throw std::runtime_error(
                    "Compile Error: Array." + methodName +
                    "() takes no arguments (line " +
                    std::to_string(node.lineNumber) + ")."
                );
            }
            if (const std::string* len = e.lookupRawArrayLength(recvRaw)) {
                std::string temp = e.newTemp("alen");
                e.emit("int64_t " + temp + " = " + *len + ";");
                e.declareNativeTemp(temp, CType::fromVType(VType::Int64));
                return temp;
            }
        }
        throw std::runtime_error(
            "Compile Error: cannot call ." + methodName +
            "() on an Array<Float64>/Array<Int64> parameter inside a "
            "native-variant function (line " +
            std::to_string(node.lineNumber) +
            ").\n"
            "  The unboxed ABI passes such parameters as a bare pointer, "
            "which carries no container. Only .size() / .length() are "
            "supported there, via the hidden length parameter. If you "
            "reached this message for .size()/.length(), the "
            "native-variant viability gate in ProgramNode::compile "
            "missed this call site. Please report the source that "
            "triggered it as a compiler bug."
        );
    }

    // Slice<T> methods. A slice has no capacity and owns no storage, so
    // only the size queries are meaningful. The receiver is usually a
    // pointer-to-view in the native ABI; read through `->`.
    if (rt && rt->kind == CType::Kind::Slice && !rt->args.empty()) {
        if (methodName == "size" || methodName == "length") {
            if (!args.empty()) {
                throw std::runtime_error(
                    "Compile Error: Slice." + methodName +
                    "() takes no arguments (line " +
                    std::to_string(node.lineNumber) + ")."
                );
            }
            std::string temp = e.newTemp("slen");
            std::string member = rt->slicePtr ? "->" : ".";
            e.emit(
                "int64_t " + temp + " = " + recvRaw + member + "size;"
            );
            e.declareNativeTemp(temp, CType::fromVType(VType::Int64));
            return temp;
        }
        throw std::runtime_error(
            "Compile Error: Slice<" + VTypeToString(rt->args[0].toVType()) +
            "> only supports .size() / .length(); '" + methodName +
            "' is not available on a borrowed view (line " +
            std::to_string(node.lineNumber) + ")."
        );
    }

    // reserve(n) / resize(n, value) on a typed Array<T>. These are
    // additive: existing push() growth is unchanged, but callers can now
    // pre-size a buffer to avoid repeated arena reallocation in a hot
    // loop. Both return the receiver so chaining keeps working.
    if ((methodName == "reserve" || methodName == "resize") && rt &&
        rt->kind == CType::Kind::Array && !rt->args.empty()) {
        VType elem = rt->args[0].toVType();
        if (elem != VType::Float64 && elem != VType::Int64 &&
            elem != VType::Float32) {
            throw std::runtime_error(
                "Compile Error: " + methodName +
                "() is only supported on Array<Float64>, Array<Float32>, "
                "and Array<Int64> (line " +
                std::to_string(node.lineNumber) + ")."
            );
        }
        size_t wantArgs = (methodName == "reserve") ? 1 : 2;
        if (args.size() != wantArgs) {
            throw std::runtime_error(
                "Compile Error: " + methodName + "() expects " +
                std::to_string(wantArgs) + " argument(s) (line " +
                std::to_string(node.lineNumber) + ")."
            );
        }
        std::string rawN = args[0]->getCExpr(e);
        std::string n = coerceToNative(e, args[0].get(), rawN, VType::Int64);
        const std::string prefix = (elem == VType::Float64)
                                       ? "vyne_array_f64_"
                                       : (elem == VType::Float32
                                              ? "vyne_array_f32_"
                                              : "vyne_array_i64_");
        if (methodName == "reserve") {
            e.emit(prefix + "reserve(&" + recvRaw + ", " + n + ");");
            return recvRaw;
        }
        std::string rawV = args[1]->getCExpr(e);
        std::string v = coerceToNative(e, args[1].get(), rawV, elem);
        e.emit(prefix + "resize(&" + recvRaw + ", " + n + ", " + v + ");");
        return recvRaw;
    }

    if (methodName == "push") {
        if (rt && rt->kind == CType::Kind::Array && !rt->args.empty()) {
            VType elem = rt->args[0].toVType();
            std::string pushFn =
                (elem == VType::Float64)
                    ? "vyne_array_f64_push"
                    : (elem == VType::Float32 ? "vyne_array_f32_push"
                                              : "vyne_array_i64_push");
            for (const auto& argNode : args) {
                std::string rawVal = argNode->getCExpr(e);
                std::string val =
                    coerceToNative(e, argNode.get(), rawVal, elem);
                e.emit(pushFn + "(&" + recvRaw + ", " + val + ");");
            }
            return recvRaw;
        }

        // Boxed push fallback — its own bind, matching the original order.
        std::string recvBoxed = e.newTemp("m_recv");
        e.emit("VyneValue " + recvBoxed + " = " + e.boxAny(recvRaw) + ";");
        for (const auto& argNode : args) {
            e.emit(
                "vyne_array_push(" + recvBoxed + ", " +
                e.boxAny(argNode->getCExpr(e)) + ");"
            );
        }
        return recvBoxed;
    }

    // .place_all(value, count) — resize in place and fill. Without this
    // handler, the method falls through to the boxed bind, which wraps
    // the VyneArray_f64 in a throwaway VyneValue and grows the wrapper
    // rather than the underlying typed array. The call site sees
    // `arr.size == 0` afterward, so any subsequent reader (including
    // `copy_to`'s pre-sized-destination guard) fails or reads garbage.
    //
    // Emission mirrors the array-literal path in collections.cpp:
    // create(N) sets size = N, then a direct data-fill populates the
    // slots. That preserves the invariant the array-literal lowering
    // relies on and keeps `create(N)` + fill as the single canonical
    // "pre-sized typed array" construction.
    if (methodName == "place_all" && rt && rt->kind == CType::Kind::Array &&
        !rt->args.empty()) {
        VType elem = rt->args[0].toVType();
        if (elem == VType::Float64 || elem == VType::Int64) {
            if (args.size() != 2) {
                throw std::runtime_error(
                    "Compile Error: place_all(value, count) expects 2 "
                    "arguments (line " +
                    std::to_string(node.lineNumber) + ")."
                );
            }
            std::string rawVal = args[0]->getCExpr(e);
            std::string val = coerceToNative(e, args[0].get(), rawVal, elem);
            std::string rawCount = args[1]->getCExpr(e);
            std::string count =
                coerceToNative(e, args[1].get(), rawCount, VType::Int64);

            const char* cElem = (elem == VType::Float64) ? "double" : "int64_t";
            std::string ctor = (elem == VType::Float64)
                                   ? "vyne_array_f64_create"
                                   : "vyne_array_i64_create";

            // Bind the count once so the loop bound, the create, and
            // the negative-count check all see the same value. Bind
            // the value once so a side-effecting expression on the LHS
            // is evaluated exactly once.
            std::string n = e.newTemp("pa_n");
            std::string v = e.newTemp("pa_v");
            std::string k = e.newTemp("pa_k");

            e.emit("int64_t " + n + " = " + count + ";");
            e.emit(
                "if (" + n +
                " < 0) { fprintf(stderr, \"Runtime error: "
                "place_all() cannot resize to a negative count\\n\"); "
                "exit(1); }"
            );
            e.emit(std::string(cElem) + " " + v + " = " + val + ";");
            e.emit(recvRaw + " = " + ctor + "(" + n + ");");
            e.emitBlockOpen(
                "for (int64_t " + k + " = 0; " + k + " < " + n + "; ++" + k +
                ") {"
            );
            e.emit(recvRaw + ".data[" + k + "] = " + v + ";");
            e.emitBlockClose();
            return recvRaw;
        }
    }

    if ((methodName == "size" || methodName == "length") && rt &&
        rt->kind == CType::Kind::Array && !rt->args.empty()) {
        std::string temp = e.newTemp("len");
        e.emit("int64_t " + temp + " = " + recvRaw + ".size;");
        e.declareNativeTemp(temp, CType::fromVType(VType::Int64));
        return temp;
    }

    return std::nullopt;
}

// ----------------------------------------------------------------
// 6. Built-in container methods on a boxed receiver
//
// pop, reverse, size/length fallback, pop_front, back, delete_at,
// sort, place_all, delete, clear. The size/length fallback is gated
// on `!receiverIsStruct` so a user-defined `size()` method wins.
//
// `delete` and `clear` are polymorphic across arrays and maps via
// vyne_delete_any / vyne_clear_any.
// ----------------------------------------------------------------
std::optional<std::string> tryEmitBuiltinArrayMethod(
    C_Emitter& e,
    const MethodCallNode& node,
    const std::string& recv,
    bool receiverIsStruct
) {
    if (receiverIsStruct)
        return std::nullopt;

    const std::string& methodName = node.getMethodName();
    const auto& args = node.getArguments();

    if (methodName == "pop") {
        std::string temp = e.newTemp("pop");
        e.emit("VyneValue " + temp + " = vyne_array_pop(" + recv + ");");
        return temp;
    }
    if (methodName == "reverse") {
        e.emit("vyne_array_reverse(" + recv + ");");
        return recv;
    }
    if (!receiverIsStruct && (methodName == "length" || methodName == "size")) {
        std::string temp = e.newTemp("len");
        e.emit(
            "VyneValue " + temp + " = vyne_int(vyne_get_sizeof(" + recv + "));"
        );
        return temp;
    }
    if (methodName == "pop_front") {
        std::string temp = e.newTemp("pf");
        e.emit("VyneValue " + temp + " = vyne_array_pop_front(" + recv + ");");
        return temp;
    }
    if (methodName == "back") {
        std::string temp = e.newTemp("bk");
        e.emit("VyneValue " + temp + " = vyne_array_back(" + recv + ");");
        return temp;
    }
    if (methodName == "delete_at") {
        std::string idx = e.boxAny(args[0]->getCExpr(e));
        std::string temp = e.newTemp("delat");
        e.emit(
            "VyneValue " + temp + " = vyne_array_delete_at(" + recv + ", (" +
            idx + ").as.i64);"
        );
        return temp;
    }
    if (methodName == "sort") {
        e.emit("vyne_array_sort(" + recv + ");");
        return recv;
    }
    if (methodName == "place_all") {
        std::string v = e.boxAny(args[0]->getCExpr(e));
        std::string c = e.boxAny(args[1]->getCExpr(e));
        e.emit(
            "vyne_array_place_all(" + recv + ", " + v + ", (" + c + ").as.i64);"
        );
        return recv;
    }
    if (methodName == "delete") {
        std::string k = e.boxAny(args[0]->getCExpr(e));
        std::string temp = e.newTemp("del");
        e.emit(
            "VyneValue " + temp + " = vyne_delete_any(" + recv + ", " + k + ");"
        );
        return temp;
    }
    if (methodName == "clear") {
        e.emit("vyne_clear_any(" + recv + ");");
        return recv;
    }
    return std::nullopt;
}

// ----------------------------------------------------------------
// 7. String methods
// ----------------------------------------------------------------
std::optional<std::string> tryEmitStringMethod(
    C_Emitter& e,
    const MethodCallNode& node,
    const std::string& recv
) {
    const std::string& methodName = node.getMethodName();
    const auto& args = node.getArguments();

    if (methodName == "substr") {
        if (args.empty()) {
            throw std::runtime_error(
                "Compile Error: substr() requires at least 1 argument (line " +
                std::to_string(node.lineNumber) + ")"
            );
        }
        std::string s = e.boxAny(args[0]->getCExpr(e));
        std::string c = (args.size() >= 2) ? e.boxAny(args[1]->getCExpr(e))
                                           : "vyne_int(-1)";
        std::string temp = e.newTemp("substr");
        e.emit(
            "VyneValue " + temp + " = vyne_string_substr(" + recv + ", (" + s +
            ").as.i64, (" + c + ").as.i64);"
        );
        return temp;
    }
    if (methodName == "find") {
        if (args.empty()) {
            throw std::runtime_error(
                "Compile Error: find() requires 1 argument (line " +
                std::to_string(node.lineNumber) + ")"
            );
        }
        std::string target = e.boxAny(args[0]->getCExpr(e));
        std::string temp = e.newTemp("find");
        e.emit(
            "VyneValue " + temp + " = vyne_string_find(" + recv + ", " +
            target + ");"
        );
        return temp;
    }
    if (methodName == "uppercase") {
        std::string temp = e.newTemp("up");
        e.emit("VyneValue " + temp + " = vyne_string_uppercase(" + recv + ");");
        return temp;
    }
    if (methodName == "lowercase") {
        std::string temp = e.newTemp("lo");
        e.emit("VyneValue " + temp + " = vyne_string_lowercase(" + recv + ");");
        return temp;
    }
    if (methodName == "trim") {
        std::string temp = e.newTemp("tr");
        e.emit("VyneValue " + temp + " = vyne_string_trim(" + recv + ");");
        return temp;
    }
    if (methodName == "replace") {
        if (args.size() < 2) {
            throw std::runtime_error(
                "Compile Error: replace() requires 2 arguments (line " +
                std::to_string(node.lineNumber) + ")"
            );
        }
        std::string o = e.boxAny(args[0]->getCExpr(e));
        std::string n = e.boxAny(args[1]->getCExpr(e));
        std::string temp = e.newTemp("rep");
        e.emit(
            "VyneValue " + temp + " = vyne_string_replace(" + recv + ", " + o +
            ", " + n + ");"
        );
        return temp;
    }
    return std::nullopt;
}

// ----------------------------------------------------------------
// 8. Struct field list: obj.fields -> Array<String>
// ----------------------------------------------------------------
std::optional<std::string> tryEmitStructFieldList(
    C_Emitter& e,
    const MethodCallNode& node,
    const std::string& recv
) {
    if (node.getMethodName() != "fields")
        return std::nullopt;

    std::string temp = e.newTemp("flds");
    e.emit("VyneValue " + temp + " = vyne_array_create(0);");
    e.emitBlockOpen("if (" + recv + ".type == V_STRUCT) {");
    e.emit("VyneStruct* __s = " + recv + ".as.strct;");
    e.emitBlockOpen("for (int __i = 0; __i < __s->field_count; __i++) {");
    e.emit(
        "vyne_array_push(" + temp + ", vyne_string(__s->fields[__i].name));"
    );
    e.emitBlockClose();
    e.emitBlockClose();
    return temp;
}

// ----------------------------------------------------------------
// 9. Map methods
// ----------------------------------------------------------------
std::optional<std::string> tryEmitMapMethod(
    C_Emitter& e,
    const MethodCallNode& node,
    const std::string& recv,
    bool receiverIsStruct
) {
    // A user-defined struct's own methods win over built-ins that share
    // a name. Without this guard, `Matrix.get(r, c)` would be
    // intercepted here, emit `vyne_map_get(struct, ...)`, and the
    // runtime type check would silently return null instead of
    // dispatching to the user's method. Same reasoning as the `size`
    // and `length` gate in tryEmitBuiltinArrayMethod.
    if (receiverIsStruct)
        return std::nullopt;

    const std::string& methodName = node.getMethodName();
    const auto& args = node.getArguments();

    if (methodName == "has") {
        if (args.size() != 1) {
            throw std::runtime_error(
                "Compile Error: has() requires exactly 1 argument (line " +
                std::to_string(node.lineNumber) + ")"
            );
        }
        std::string arg = e.boxAny(args[0]->getCExpr(e));
        std::string temp = e.newTemp("has");
        e.emit(
            "VyneValue " + temp + " = vyne_bool(vyne_map_has(" + recv + ", " +
            arg + "));"
        );
        return temp;
    }

    // m.get(k) -> value or null. Same semantics as m[k] but chains and
    // reads explicitly. Null when the key is absent, when the receiver
    // is not a map, or when k is not a string — all three are the
    // "something didn't resolve" case for a lookup.
    if (methodName == "get") {
        if (args.size() != 1) {
            throw std::runtime_error(
                "Compile Error: get() requires exactly 1 argument (line " +
                std::to_string(node.lineNumber) + ")"
            );
        }
        std::string key = e.boxAny(args[0]->getCExpr(e));
        std::string temp = e.newTemp("mget");
        e.emit(
            "VyneValue " + temp + " = vyne_map_get(" + recv + ", " + key + ");"
        );
        return temp;
    }

    // m.get_or(k, default) -> value if the key is present, default
    // otherwise. Uses `has` rather than a null-value probe, so a map
    // that legitimately stores null under k returns null, not default.
    // Two probes into the same table; correctness first, micro-optimise
    // later if a profile ever asks for it.
    if (methodName == "get_or") {
        if (args.size() != 2) {
            throw std::runtime_error(
                "Compile Error: get_or() requires exactly 2 arguments (line " +
                std::to_string(node.lineNumber) + ")"
            );
        }
        std::string key = e.boxAny(args[0]->getCExpr(e));
        std::string dflt = e.boxAny(args[1]->getCExpr(e));
        std::string temp = e.newTemp("mor");
        e.emit(
            "VyneValue " + temp + " = vyne_map_has(" + recv + ", " + key +
            ") "
            "? vyne_map_get(" +
            recv + ", " + key +
            ") "
            ": " +
            dflt + ";"
        );
        return temp;
    }

    // m.is_empty() -> Bool. Inline type check, not `vyne_get_sizeof`,
    // because the fallback for non-map types returns 8 and would make
    // `is_empty` on a non-map return a plausible-looking false.
    if (methodName == "is_empty") {
        if (!args.empty()) {
            throw std::runtime_error(
                "Compile Error: is_empty() takes no arguments (line " +
                std::to_string(node.lineNumber) + ")"
            );
        }
        std::string temp = e.newTemp("mempty");
        e.emit(
            "VyneValue " + temp + " = vyne_bool(" + recv +
            ".type == V_MAP && " + recv + ".as.map->size == 0);"
        );
        return temp;
    }

    if (methodName == "keys") {
        if (!args.empty()) {
            throw std::runtime_error(
                "Compile Error: keys() takes no arguments (line " +
                std::to_string(node.lineNumber) + ")"
            );
        }
        std::string temp = e.newTemp("keys");
        e.emit("VyneValue " + temp + " = vyne_map_keys(" + recv + ");");
        return temp;
    }

    if (methodName == "values") {
        if (!args.empty()) {
            throw std::runtime_error(
                "Compile Error: values() takes no arguments (line " +
                std::to_string(node.lineNumber) + ")"
            );
        }
        std::string temp = e.newTemp("vals");
        e.emit("VyneValue " + temp + " = vyne_map_values(" + recv + ");");
        return temp;
    }

    if (methodName == "set") {
        if (args.size() != 2) {
            throw std::runtime_error(
                "Compile Error: set() requires exactly 2 arguments (line " +
                std::to_string(node.lineNumber) + ")"
            );
        }
        std::string k = e.boxAny(args[0]->getCExpr(e));
        std::string v = e.boxAny(args[1]->getCExpr(e));
        e.emit("vyne_map_set(" + recv + ", " + k + ", " + v + ");");
        return v;
    }

    return std::nullopt;
}

// ----------------------------------------------------------------
// 10. User-defined struct method (last resort)
// ----------------------------------------------------------------
std::optional<std::string> tryEmitStructMethod(
    C_Emitter& e,
    const MethodCallNode& node,
    const std::string& recv
) {
    const std::string& methodName = node.getMethodName();
    const auto& args = node.getArguments();

    std::string temp = e.newTemp("mret");
    int argSize = (int)args.size();
    std::string argArr = e.newTemp("m_args");

    e.emit("VyneValue " + temp + " = vyne_null();");
    e.emitBlockOpen("if (" + recv + ".type == V_STRUCT) {");
    e.emit(
        "VyneValue* " + argArr +
        " = (VyneValue*)arena_alloc(sizeof(VyneValue) * " +
        std::to_string(argSize + 1) + ");"
    );
    e.emit(argArr + "[0] = " + recv + ";");
    for (int i = 0; i < argSize; ++i) {
        e.emit(
            argArr + "[" + std::to_string(i + 1) +
            "] = " + e.boxAny(args[i]->getCExpr(e)) + ";"
        );
    }
    e.emit(
        temp + " = vyne_struct_call(" + recv + ", \"" + methodName + "\", " +
        std::to_string(argSize + 1) + ", " + argArr + ");"
    );
    e.emitBlockClose();
    return temp;
}

} // namespace

// ============================================================
// ENTRY POINT
// ============================================================

std::string MethodCallNode::getCExpr(C_Emitter& e) const {
    std::string recvPath = receiverPath(receiver.get());

    if (auto r = tryEmitNativeModuleMethod(e, *this, recvPath))
        return *r;
    if (auto r = tryEmitInterfaceConstructor(e, *this, recvPath))
        return *r;
    if (auto r = tryEmitGroupMethod(e, *this, recvPath))
        return *r;

    // The tail: receiver is evaluated exactly once, before every handler
    // below. Argument evaluation inside each handler follows source order.
    std::string recvRaw = receiver->getCExpr(e);

    if (auto r = tryEmitByteAt(e, *this, recvRaw))
        return *r;
    // Scratch methods fire *before* the typed-array handler so a
    // shaped-array receiver never reaches the `VyneArray_f64`
    // lowering. The handler also throws a Vyne-level diagnostic for
    // unsupported names — better than falling through to the boxed
    // bind, which would emit invalid C for a `double v_x[N]`.
    if (auto r = tryEmitScratchMethod(e, *this, recvRaw))
        return *r;
    if (auto r = tryEmitTypedArrayMethod(e, *this, recvRaw))
        return *r;

    // From here on the receiver must be boxed. Bind once, share with
    // every subsequent handler.
    std::string recv = e.newTemp("m_recv");
    e.emit("VyneValue " + recv + " = " + e.boxAny(recvRaw) + ";");

    bool receiverIsStruct = receiverNamesStruct(e, receiver.get());

    if (auto r = tryEmitBuiltinArrayMethod(e, *this, recv, receiverIsStruct))
        return *r;
    if (auto r = tryEmitStringMethod(e, *this, recv))
        return *r;
    if (auto r = tryEmitStructFieldList(e, *this, recv))
        return *r;
    if (auto r = tryEmitMapMethod(e, *this, recv, receiverIsStruct))
        return *r;
    if (auto r = tryEmitStructMethod(e, *this, recv))
        return *r;

    return "vyne_null()";
}

void MethodCallNode::compile(C_Emitter& e) const {
    getCExpr(e);
}
