#include "lexer.h"
#include "parser.h"
#include "semantic_validator.h"
#include "codegen_cpp.h"
#include "codegen_c.h"
#include <algorithm>
#include <fstream>
#include <sstream>
#include <cstdio>
#include <cstring>
#include <map>
#include <set>
#include <vector>

static void printUsage(const char* prog) {
    fprintf(stderr, "Usage: %s [options] <file1.bidl> [file2.bidl ...]\n", prog);
    fprintf(stderr, "Options:\n");
    fprintf(stderr, "  --lang=<cpp|c|all>        Target language (default: cpp)\n");
    fprintf(stderr, "  --output=<dir>            Output directory (default: .)\n");
    fprintf(stderr, "  --dep-file=<file>         Generate Makefile dependency file\n");
    fprintf(stderr, "  --output-basename=<name>  Override output base name (single explicit package)\n");
    fprintf(stderr, "  --no-import-generation    Generate only explicitly listed packages\n");
    fprintf(stderr, "  --help                    Show this help\n");
}

/* @brief 从路径中提取文件名
 * @param[in] path 路径
 * @return 不含目录的文件名
 */
static std::string extractBasename(const std::string& path) {
    std::string basename = path;
    size_t slash = basename.find_last_of("/\\");
    if (slash != std::string::npos) basename = basename.substr(slash + 1);
    return basename;
}

/* @brief 为单个逻辑包 AST 生成代码
 * @param[in] ast 合并后的包 AST
 * @param[in] lang 目标语言（cpp/c/all）
 * @param[in] output_dir 输出目录
 * @param[in] basename 输出基名（不含 .h/.cpp 后缀）
 * @param[in] context 全量解析上下文（用于跨包类型哈希展开与 include 基名）
 * @return 成功返回 true
 */
static bool generateForAst(const omnic::AstFile& ast, const std::string& lang,
                           const std::string& output_dir, const std::string& basename,
                           const omnic::ParseContext& context) {
    if (basename.empty()) return false;

    bool ok = true;
    if (lang == "cpp" || lang == "all") {
        omnic::CppCodeGen gen;
        if (!gen.generate(ast, output_dir, basename, context)) {
            fprintf(stderr, "Error: Failed to generate C++ code for package %s (%s)\n",
                    ast.package_name.c_str(), basename.c_str());
            ok = false;
        } else {
            printf("Generated: %s/%s.h\n", output_dir.c_str(), basename.c_str());
            printf("Generated: %s/%s.cpp\n", output_dir.c_str(), basename.c_str());
        }
    }

    if (lang == "c" || lang == "all") {
        omnic::CCodeGen gen;
        if (!gen.generate(ast, output_dir, basename, context)) {
            fprintf(stderr, "Error: Failed to generate C code for package %s (%s)\n",
                    ast.package_name.c_str(), basename.c_str());
            ok = false;
        } else {
            printf("Generated: %s/%s_c.h\n", output_dir.c_str(), basename.c_str());
            printf("Generated: %s/%s.c\n", output_dir.c_str(), basename.c_str());
        }
    }

    return ok;
}

/* @brief 生成 Makefile 格式依赖文件
 * @param[in] dep_file_path 依赖文件路径
 * @param[in] output_dir 输出目录
 * @param[in] main_basename 主包输出基名
 * @param[in] lang 目标语言（cpp/c/all）
 * @param[in] ctx 解析上下文
 * @param[in] inputs 本次命令行显式输入文件
 * @return 成功返回 true
 */
static bool generateDepFile(const std::string& dep_file_path,
                            const std::string& output_dir,
                            const std::string& main_basename,
                            const std::string& lang,
                            const omnic::ParseContext& ctx,
                            const std::vector<std::string>& inputs) {
    std::ofstream dep(dep_file_path.c_str());
    if (!dep.is_open()) {
        fprintf(stderr, "Error: Cannot create dep-file: %s\n", dep_file_path.c_str());
        return false;
    }

    if (lang == "cpp" || lang == "all") {
        dep << output_dir << "/" << main_basename << ".h ";
        dep << output_dir << "/" << main_basename << ".cpp";
    }
    if (lang == "all") dep << " ";
    if (lang == "c" || lang == "all") {
        dep << output_dir << "/" << main_basename << "_c.h ";
        dep << output_dir << "/" << main_basename << ".c";
    }

    dep << " :";
    std::set<std::string> deps;
    for (size_t i = 0; i < inputs.size(); ++i) deps.insert(inputs[i]);
    for (size_t i = 0; i < ctx.all_files.size(); ++i) deps.insert(ctx.all_files[i]);
    for (std::set<std::string>::const_iterator it = deps.begin(); it != deps.end(); ++it) {
        dep << " " << *it;
    }
    dep << "\n";
    return true;
}

int main(int argc, char* argv[]) {
    std::string lang = "cpp";
    std::string output_dir = ".";
    std::string dep_file;
    std::string output_basename;
    bool output_basename_set = false;
    bool no_import_generation = false;
    std::vector<std::string> input_files;

    for (int i = 1; i < argc; ++i) {
        std::string arg = argv[i];
        if (arg.find("--lang=") == 0) {
            lang = arg.substr(7);
        } else if (arg.find("--output=") == 0) {
            output_dir = arg.substr(9);
        } else if (arg.find("--dep-file=") == 0) {
            dep_file = arg.substr(11);
        } else if (arg.find("--output-basename=") == 0) {
            output_basename = arg.substr(18);
            output_basename_set = true;
        } else if (arg == "--no-import-generation") {
            no_import_generation = true;
        } else if (arg == "--help") {
            printUsage(argv[0]);
            return 0;
        } else if (!arg.empty() && arg[0] != '-') {
            input_files.push_back(arg);
        } else {
            fprintf(stderr, "Unknown option: %s\n", arg.c_str());
            return 1;
        }
    }

    if (input_files.empty()) {
        fprintf(stderr, "Error: No input file specified\n");
        printUsage(argv[0]);
        return 1;
    }
    if (lang != "cpp" && lang != "c" && lang != "all") {
        fprintf(stderr, "Error: Invalid language '%s' (expected cpp, c, or all)\n", lang.c_str());
        return 1;
    }
    if (output_basename_set && output_basename.empty()) {
        fprintf(stderr, "Error: --output-basename requires a non-empty value\n");
        return 1;
    }
    if (output_basename_set) {
        // 防止覆盖目录外的路径或生成带目录的异常文件名
        if (output_basename.find('/') != std::string::npos
            || output_basename.find('\\') != std::string::npos) {
            fprintf(stderr, "Error: --output-basename must not contain path separators\n");
            return 1;
        }
    }

    omnic::ParseContext ctx;
    std::vector<std::string> explicit_packages;
    omnic::AstFile first_fragment;
    bool have_fragment = false;

    for (size_t fi = 0; fi < input_files.size(); ++fi) {
        const std::string& input_file = input_files[fi];
        std::ifstream ifs(input_file.c_str());
        if (!ifs.is_open()) {
            fprintf(stderr, "Error: Cannot open file: %s\n", input_file.c_str());
            return 1;
        }
        ifs.seekg(0, std::ios::end);
        const std::streamoff source_size = ifs.tellg();
        if (source_size < 0 ||
            static_cast<unsigned long long>(source_size) > omnic::IDLC_MAX_SOURCE_BYTES_PER_FILE) {
            fprintf(stderr, "Error: IDL source size limit exceeded: %s\n", input_file.c_str());
            return 1;
        }
        ifs.seekg(0, std::ios::beg);

        std::stringstream ss;
        ss << ifs.rdbuf();
        std::string source = ss.str();
        ifs.close();

        omnic::Lexer lexer(source);
        omnic::Parser parser(lexer, ctx, input_file);
        omnic::AstFile fragment;
        if (!parser.parse(fragment)) {
            fprintf(stderr, "Parse error: %s\n", parser.errorMessage().c_str());
            return 1;
        }
        if (!have_fragment) {
            first_fragment = fragment;
            have_fragment = true;
        }
        if (!fragment.package_name.empty()
            && std::find(explicit_packages.begin(), explicit_packages.end(),
                         fragment.package_name) == explicit_packages.end()) {
            explicit_packages.push_back(fragment.package_name);
        }
    }

    // 选择主包用于语义校验入口（校验覆盖上下文中所有已加载包）
    omnic::AstFile root;
    if (!explicit_packages.empty()) {
        std::map<std::string, omnic::AstFile>::const_iterator it =
            ctx.loaded_packages.find(explicit_packages[0]);
        if (it != ctx.loaded_packages.end()) root = it->second;
    }
    if (root.package_name.empty()) root = first_fragment;

    std::string semantic_error;
    if (!omnic::validateSemantics(root, ctx, semantic_error)) {
        fprintf(stderr, "Semantic error: %s\n", semantic_error.c_str());
        return 1;
    }

    // 计算每个逻辑包输出基名：单文件包沿用文件基名，多文件包默认 <package>.bidl
    for (std::map<std::string, omnic::AstFile>::const_iterator it = ctx.loaded_packages.begin();
         it != ctx.loaded_packages.end(); ++it) {
        const std::string& pkg = it->first;
        std::string base;
        std::map<std::string, std::vector<std::string> >::const_iterator pf =
            ctx.package_files.find(pkg);
        if (pf != ctx.package_files.end() && pf->second.size() == 1) {
            base = extractBasename(pf->second[0]);
        } else {
            base = pkg + ".bidl";
        }
        ctx.package_output_basenames[pkg] = base;
    }
    if (!output_basename.empty()) {
        if (explicit_packages.size() != 1) {
            fprintf(stderr, "Error: --output-basename requires exactly one explicit package "
                            "(got %zu)\n", explicit_packages.size());
            return 1;
        }
        ctx.package_output_basenames[explicit_packages[0]] = output_basename;
    }

    std::vector<std::string> generate_packages;
    if (no_import_generation) {
        generate_packages = explicit_packages;
    } else {
        for (std::map<std::string, omnic::AstFile>::const_iterator it = ctx.loaded_packages.begin();
             it != ctx.loaded_packages.end(); ++it) {
            generate_packages.push_back(it->first);
        }
    }

    const std::string primary_package =
        explicit_packages.empty() ? std::string() : explicit_packages[0];
    bool ok = true;
    // 先为非主包生成（保持既有“依赖先输出、主包最后”的顺序）
    for (size_t i = 0; i < generate_packages.size(); ++i) {
        if (generate_packages[i] == primary_package) continue;
        std::map<std::string, omnic::AstFile>::const_iterator it =
            ctx.loaded_packages.find(generate_packages[i]);
        if (it == ctx.loaded_packages.end()) {
            fprintf(stderr, "Error: Package '%s' was not loaded\n", generate_packages[i].c_str());
            ok = false;
            continue;
        }
        if (!generateForAst(it->second, lang, output_dir,
                            ctx.package_output_basenames[generate_packages[i]], ctx)) {
            ok = false;
        }
    }
    if (!primary_package.empty()
        && std::find(generate_packages.begin(), generate_packages.end(), primary_package)
               != generate_packages.end()) {
        std::map<std::string, omnic::AstFile>::const_iterator it =
            ctx.loaded_packages.find(primary_package);
        if (it == ctx.loaded_packages.end()) {
            fprintf(stderr, "Error: Primary package '%s' was not loaded\n",
                    primary_package.c_str());
            ok = false;
        } else if (!generateForAst(it->second, lang, output_dir,
                                   ctx.package_output_basenames[primary_package], ctx)) {
            ok = false;
        }
    }

    if (!dep_file.empty()) {
        if (primary_package.empty()) {
            fprintf(stderr, "Error: --dep-file requires an input file with a package\n");
            ok = false;
        } else {
            const std::string main_basename = ctx.package_output_basenames[primary_package];
            if (!generateDepFile(dep_file, output_dir, main_basename, lang, ctx, input_files)) {
                ok = false;
            }
        }
    }

    return ok ? 0 : 1;
}
