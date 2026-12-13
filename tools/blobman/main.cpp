// blobman -- packs the CHR blob from a manifest (demo/chr/config.toml) and emits
// a header of symbolic tile ids beside it, so tile ids are never hand-assigned
// and are usable in constexpr tables. tools/animator reads the same manifest.
// An entry with `frames = N` splits its size into N same-layout slices: each
// include names its `_1` file, and `_2`..`_N` beside it fill the later slices
// (a missing one repeats the frame before it).

#include <algorithm>
#include <cctype>
#include <cerrno>
#include <cstring>
#include <iomanip>
#include <iostream>
#include <fstream>
#include <filesystem>
#include <sstream>
#include <string>
#include <vector>
#include <toml++/toml.h>

#ifdef _WIN32
    #include <io.h>
    #define BLOBMAN_ACCESS  _access
    #define BLOBMAN_W_OK    2
#else
    #include <unistd.h>
    #define BLOBMAN_ACCESS  access
    #define BLOBMAN_W_OK    W_OK
#endif

namespace {
    struct blobInclude {
        std::string name;       // symbol taken from the include filename
        std::string path;       // source path, kept for conflict reporting
        int         offset{};   // byte offset inside the entry
        int         size{};     // bytes taken from the file
    };

    struct entry {
        std::string_view            name;         // must be a real string
        int                         LMA{};        // pos in chr rom
        int                         size{};       // size of entry, every frame
        int                         frames{1};    // equal slices of size, each one bank
        char*                       data{};       // temp of buffer data
        std::string_view*           includes{};   // includes for tile naming
        std::vector<blobInclude>    files{};      // resolved includes, in pack order
    };

    enum eCommand {
        Bad,
        Help,
        Input,
        Output,
        Verbose,
        SetIncludeLang,
        End
    };

    enum eLanguage {
        noLang,
        ca65,
        c
    };

    constexpr int tileSize = 16;
}

static toml::table              config;
static bool                     verbose;
static char*                    buffer;
static size_t                   bufferSize;
static bool                     ProcessConfig();
static bool                     WriteBlob();
static entry*                   entries;
static size_t                   entryCount;
static std::filesystem::path    outputFile;
static std::filesystem::path    headerFile;
static const char*              manifestPath;

static eCommand     GetCommand(const char* token);
static void         ShowHelpMessage();
static eLanguage    GetIncludeLang(const char* token);
static bool         ResolveWriteTarget(const char* token, const char* label,
                                       std::filesystem::path& dest);
static bool         GenerateHeader();

int main(const int argc, char *argv[]) {
    if (argc < 2) {
        std::cout << "blobman requires a input toml file and an output file\n";
        ShowHelpMessage();
        return -1;
    }

    eLanguage includeLang = noLang;
    for (int i = 1; i < argc; i++) {
        switch (GetCommand(argv[i])) {
            case Bad:
                std::cout << "Expected valid command, but got: " << argv[i] << '\n';
                return -1;

            case Help:
                ShowHelpMessage();
                return 0;

            case Input:
                if (++i >= argc) {
                    std::cout << "input command must be followed by a filepath\n";
                    return -1;
                }

                if (manifestPath) {
                    std::cout << "input manifest specified more than once\n";
                    return -1;
                }

                manifestPath = argv[i];
                try {
                    config = toml::parse_file(manifestPath);
                } catch (const toml::parse_error& err) {
                    std::cerr << "failed to parse " << manifestPath << ":\n"
                              << err.description() << "\n  (" << err.source().begin << ")\n";
                    return -1;
                }

                break;

            case Output:
                if (++i >= argc) {
                    std::cout << "output command must be followed by a filepath\n";
                    return -1;
                }

                if (!outputFile.empty()) {
                    std::cout << "output file specified more than once\n";
                    return -1;
                }

                if (!ResolveWriteTarget(argv[i], "output file", outputFile)) return -1;
                break;

            case End:
                std::cout << "GetCommand returned enum 'END' this should not be possible.\n";
                return -1;

            case Verbose:
                verbose = true;
                break;

            case SetIncludeLang:
                if (++i >= argc) {
                    std::cout << "language command must be followed by a language specifier\n";
                    return -1;
                }

                if (includeLang = GetIncludeLang(argv[i]); includeLang == noLang) {
                    std::cout << "bad include language specifier\n";
                    return -1;
                }
                break;
        }
    }

    if (includeLang == noLang) {
        std::cout << "requires at least one language for exporting\n";
        return -1;
    }

    if (!manifestPath) {
        std::cout << "no input manifest provided, see --help\n";
        return -1;
    }

    if (!ProcessConfig()) return -1;

    if (entries == nullptr || entryCount == 0) {
        std::cout << "manifest declares no entries: " << manifestPath << '\n';
        return -1;
    }

    if (outputFile.empty()) {
        std::cout << "no output file provided, see --help\n";
        return -1;
    }

    std::filesystem::path derived = outputFile;
    derived.replace_extension(".h");
    if (!ResolveWriteTarget(derived.string().c_str(), "generated header", headerFile)) return -1;

    if (std::filesystem::path(outputFile).lexically_normal() ==
        std::filesystem::path(headerFile).lexically_normal()) {
        std::cout << "blob and generated header resolve to the same file: "
                  << outputFile.string() << '\n';
        return -1;
    }

    if (!WriteBlob()) return -1;

    switch (includeLang) {
        case c:
            if (!GenerateHeader()) return -1;
            break;

        case ca65:
            std::cout << "ca65 include generation is not implemented yet\n";
            return -1;

        case noLang:
            break;
    }

    std::cout << "All jobs done\n";
    return 0;
}

void ShowHelpMessage() {
    std::cout <<
        "blobman -- packs files into fixed-size binary blobs from a toml manifest\n"
        "\n"
        "usage: blobman -i <manifest.toml> -o <blob.bin> -l <lang> [-v]\n"
        "\n"
        "  -h  --help     prints this help message\n"
        "  -i  --input    pass input toml file for processing\n"
        "  -o  --output   output blob file, created or completely replaced\n"
        "                 (the housing directory must already exist)\n"
        "  -l  --lang     language used for generated includes, written beside the\n"
        "                 blob with a language appropriate extension\n"
        "  -v  --verbose  enable verbose mode\n";
}

static const char* shortFormMatches[] = {
    "-h",   // help
    "-i",   // input
    "-o",   // output
    "-v",   // verbose
    "-l"    // set include language
};

static const char* longFormMatches[] = {
    "--help",       // help
    "--input",      // input
    "--output",     // output
    "--verbose",    // verbose
    "--lang"        // set include language
};

static constexpr int commandMatchCount = End - Help;
static_assert(std::size(shortFormMatches) == commandMatchCount);
static_assert(std::size(longFormMatches)  == commandMatchCount);

eCommand GetCommand(const char* token) {
    for (int i = 0; i < commandMatchCount; i++) {
        if (strcmp(token, shortFormMatches[i]) == 0 ||
            strcmp(token, longFormMatches[i])  == 0) {
            return static_cast<eCommand>(i + Help);
        }
    }
    return Bad;
}

bool ResolveWriteTarget(const char* token, const char* label, std::filesystem::path& dest) {
    if (token[0] == '\0') {
        std::cout << label << " path is empty\n";
        return false;
    }

    const std::filesystem::path out = token;
    if (!out.has_filename()) {
        std::cout << label << ": " << token << " does not name a file\n";
        return false;
    }

    std::filesystem::path parent = out.parent_path();
    if (parent.empty()) parent = ".";

    std::error_code ec;
    const auto parentSt = std::filesystem::status(parent, ec);
    if (ec || parentSt.type() == std::filesystem::file_type::not_found) {
        std::cout << label << " directory does not exist: " << parent.string();
        if (ec) std::cout << ": " << ec.message();
        std::cout << '\n';
        return false;
    }

    if (!std::filesystem::is_directory(parentSt)) {
        std::cout << label << " directory: " << parent.string() << " is not a directory\n";
        return false;
    }

    const auto outSt = std::filesystem::status(out, ec);
    if (ec && outSt.type() != std::filesystem::file_type::not_found) {
        std::cout << label << ": " << out.string() << ": " << ec.message() << '\n';
        return false;
    }

    switch (outSt.type()) {
        case std::filesystem::file_type::not_found:
            if (BLOBMAN_ACCESS(parent.string().c_str(), BLOBMAN_W_OK) != 0) {
                std::cout << "cannot write into " << label << " directory: " << parent.string()
                          << ": " << std::strerror(errno) << '\n';
                return false;
            }
            break;

        case std::filesystem::file_type::regular:
            if (BLOBMAN_ACCESS(out.string().c_str(), BLOBMAN_W_OK) != 0) {
                std::cout << "cannot replace " << label << ": " << out.string()
                          << ": " << std::strerror(errno) << '\n';
                return false;
            }
            break;

        case std::filesystem::file_type::directory:
            std::cout << label << ": " << out.string() << " is a directory, not a file\n";
            return false;

        default:
            std::cout << label << ": " << out.string()
                      << " is not a regular file, refusing to replace it\n";
            return false;
    }

    dest = out;
    return true;
}

bool ProcessConfig() {
    const auto manifest = config["manifest"].as_table();
    if (!manifest) {
        std::cout << "requires a [manifest] table holding the blob metadata\n";
        return false;
    }

    const int sBuffer = (*manifest)["size"].value_or(0);
    if (sBuffer <= 0) {
        std::cout << "blob size must be a non-zero positive integer\n";
        return false;
    }

    bufferSize = static_cast<size_t>(sBuffer);
    buffer = new char[bufferSize]{};    // gaps between entries stay zeroed

    entries = new entry[config.size()];

    int i = 0;
    for (auto&& [key, node] : config) {
        if (key.str() == "manifest") continue;  // metadata, not an entry

        const auto& entry = node.as_table();
        if (!entry) {
            std::cout << "Top level may only contain entry tables\n";
            return false;
        }
        entries[i].name = key.str();

        const int LMA = (*entry)["LMA"].value_or(-1);
        if (LMA < 0) {
            std::cout << "positive integer member 'LMA' missing from entry: " << key.str() << '\n';
            return false;
        }
        entries[i].LMA = LMA;


        const int size = (*entry)["size"].value_or(-1);
        if (size <= 0) {
            std::cout << "positive non-zero integer member 'size' missing from entry: " << key.str() << '\n';
            return false;
        }
        if (static_cast<size_t>(LMA) + static_cast<size_t>(size) > bufferSize) {
            std::cout << "entry: " << key.str() << " does not fit inside the blob\n";
            return false;
        }
        entries[i].size = size;
        entries[i].data = new char[size]{};   // ready buffer

        const int frames = (*entry)["frames"].value_or(1);
        if (frames <= 0 || size % frames || (size / frames) % tileSize) {
            std::cout << "'frames' must be a positive integer splitting 'size' into whole tiles, in entry: "
                      << key.str() << '\n';
            return false;
        }
        entries[i].frames = frames;
        const size_t frameSize = static_cast<size_t>(size / frames);

        if (const auto includes = (*entry)["includes"].as_array()) {
            size_t blobProgress = 0;
            for (const auto& include : *includes) {
                const auto path = include.value<std::string>();
                if (!path) {
                    std::cout << "all includes must be a filepath, in entry: " << key.str() << '\n';
                    return false;
                }

                const std::filesystem::path first = *path;
                std::string symbol = first.stem().string();
                if (frames > 1) {
                    if (symbol.size() < 3 || !symbol.ends_with("_1")) {
                        std::cout << "include " << *path << " in framed entry: " << key.str()
                                  << " must name its first frame, <name>_1\n";
                        return false;
                    }
                    symbol.resize(symbol.size() - 2);
                }

                const size_t begin = blobProgress;
                std::streamoff includeSize = -1;
                for (int f = 0; f < frames; f++) {
                    const std::filesystem::path framePath = f == 0 ? first :
                        first.parent_path() / (symbol + '_' + std::to_string(f + 1) + first.extension().string());
                    char* const dest = entries[i].data + static_cast<size_t>(f) * frameSize + begin;

                    auto includeFile = std::ifstream(framePath, std::ios::binary);
                    if (!includeFile) {
                        if (f == 0) {
                            std::cout << "include file not found: " << *path << '\n';
                            return false;
                        }
                        memcpy(dest, dest - frameSize, static_cast<size_t>(includeSize));   // holds the last frame
                        continue;
                    }

                    includeFile.seekg(0, std::ios::end);
                    const std::streamoff frameBytes = includeFile.tellg();
                    if (frameBytes < 0) {
                        std::cout << "could not measure include file: " << framePath.string() << '\n';
                        return false;
                    }

                    if (f == 0) {
                        includeSize = frameBytes;
                        if (begin + static_cast<size_t>(includeSize) > frameSize) {
                            std::cout << "overflowed blob: " << entries[i].name << " at include " << *path << '\n';
                            return false;
                        }
                    } else if (frameBytes != includeSize) {
                        std::cout << "frame " << framePath.string() << " is " << frameBytes
                                  << " bytes, but its first frame is " << includeSize << '\n';
                        return false;
                    }

                    includeFile.seekg(0, std::ios::beg);
                    includeFile.read(dest, frameBytes);
                    if (includeFile.gcount() != frameBytes) {
                        std::cout << "failed reading include file: " << framePath.string() << '\n';
                        return false;
                    }
                }

                entries[i].files.push_back({
                    symbol,
                    *path,
                    static_cast<int>(begin),
                    static_cast<int>(includeSize)
                });

                blobProgress += static_cast<size_t>(includeSize);
            }

            if (verbose) {
                std::cout << "entry: " << entries[i].name << " filled " << blobProgress
                          << " of " << frameSize << " bytes";
                if (frames > 1) std::cout << " in each of " << frames << " frames";
                std::cout << '\n';
            }
        } else if (verbose) {
            std::cout << "No includes for entry: " << key.str() << '\n';
        }

        memcpy(buffer + LMA, entries[i].data, entries[i].size);
        i++;
    }

    entryCount = static_cast<size_t>(i);

    std::sort(entries, entries + entryCount,
              [](const entry& a, const entry& b) { return a.LMA < b.LMA; });

    for (size_t n = 1; n < entryCount; n++) {
        const entry& prev = entries[n - 1];
        if (prev.LMA + prev.size > entries[n].LMA) {
            std::cout << "entry: " << entries[n].name << " overlaps entry: "
                      << prev.name << '\n';
            return false;
        }
    }

    return true;
}

bool WriteBlob() {
    for (size_t i = 0; i < entryCount; i++) {
        const entry& e = entries[i];

        const std::filesystem::path name = std::string(e.name);
        if (name.empty() || name.has_parent_path() || !name.has_filename()) {
            std::cout << "entry name is not a usable identifier: " << e.name << '\n';
            return false;
        }
    }

    auto outFile = std::ofstream(outputFile, std::ios::binary | std::ios::trunc);
    if (!outFile) {
        std::cout << "could not open output file: " << outputFile.string()
                  << ": " << std::strerror(errno) << '\n';
        return false;
    }

    outFile.write(buffer, static_cast<std::streamsize>(bufferSize));
    outFile.close();
    if (!outFile) {
        std::cout << "failed writing output file: " << outputFile.string() << '\n';
        return false;
    }

    if (verbose) {
        std::cout << "written file: " << outputFile.string()
                  << " (" << bufferSize << " bytes, " << entryCount << " entries)\n";
    }

    return true;
}

static std::string MakeIdentifier(const std::string_view raw) {
    std::string id;
    id.reserve(raw.size());
    for (const char ch : raw) {
        id += (std::isalnum(static_cast<unsigned char>(ch)) || ch == '_') ? ch : '_';
    }

    if (id.empty()) return id;
    if (std::isdigit(static_cast<unsigned char>(id.front()))) id.insert(id.begin(), '_');
    return id;
}

static std::string Hex(const unsigned long value, const int width) {
    std::ostringstream hex;
    hex << "0x" << std::hex << std::nouppercase << std::setfill('0') << std::setw(width) << value;
    return hex.str();
}

bool GenerateHeader() {
    static constexpr std::string_view lmaSymbol  = "__lma";
    static constexpr std::string_view sizeSymbol = "__size";

    std::ostringstream header;
    header << "#pragma once\n\n"
              "// generated by blobman";
    if (manifestPath) header << " from " << manifestPath;
    header << " -- do not edit\n\n";

    header << "namespace blob {\n";

    for (size_t i = 0; i < entryCount; i++) {
        const entry& e = entries[i];

        const std::string entryName = MakeIdentifier(e.name);
        if (entryName.empty()) {
            std::cout << "entry name does not fold into an identifier: " << e.name << '\n';
            return false;
        }

        struct genSymbol {
            std::string         name;   // folded identifier
            int                 rom{};  // character rom tile index it resolves to
            const blobInclude*  from{}; // include that produced it
        };

        std::vector<genSymbol> symbols;
        symbols.reserve(e.files.size());
        size_t widest = std::max(lmaSymbol.size(), sizeSymbol.size());

        for (const blobInclude& f : e.files) {
            const std::string symbol = MakeIdentifier(f.name);
            if (symbol.empty()) {
                std::cout << "include name does not fold into an identifier: " << f.name
                          << ", in entry: " << e.name << '\n';
                return false;
            }

            if (symbol == lmaSymbol || symbol == sizeSymbol) {
                std::cout << "include symbol collides with " << symbol << ": " << f.name
                          << ", in entry: " << e.name << '\n';
                return false;
            }

            for (const genSymbol& taken : symbols) {
                if (taken.name == symbol) {
                    std::cout << "naming conflict in entry: " << e.name << ": '"
                              << taken.from->path << "' and '" << f.path
                              << "' both name the symbol '" << symbol << "'\n";
                    return false;
                }
            }

            if (f.offset % tileSize) {
                std::cout << "include " << f.name << " in entry: " << e.name
                          << " does not start on a tile boundary\n";
                return false;
            }

            const int rom = (e.LMA + f.offset) / tileSize;

            symbols.push_back({ symbol, rom, &f });
            widest = std::max(widest, symbol.size());
        }

        header << "\n    // " << e.name << " entry\n"
                  "    namespace " << entryName << " {\n";

        static constexpr std::string_view tileType  = "unsigned short";
        static constexpr std::string_view placeType = "unsigned long ";

        if (!symbols.empty()) {
            header << "        // tile indices into character rom; see ppu::ChrWindow for\n"
                      "        // turning one into the index the ppu reads\n";
        }
        for (const genSymbol& s : symbols) {
            header << "        constexpr " << tileType << ' ' << std::left
                   << std::setw(static_cast<int>(widest)) << s.name << " = "
                   << Hex(static_cast<unsigned long>(s.rom), 4) << ";\n";
        }

        header << "        constexpr " << placeType << ' ' << std::left
               << std::setw(static_cast<int>(widest))
               << lmaSymbol << " = " << Hex(static_cast<unsigned long>(e.LMA), 4)
               << "; // byte offset, used for BankOf()\n"
                  "        constexpr " << placeType << ' ' << std::left
               << std::setw(static_cast<int>(widest))
               << sizeSymbol << " = " << Hex(static_cast<unsigned long>(e.size), 4)
               << "; // bytes the entry occupies\n"
                  "    }\n";
    }

    header << "}\n";

    auto outFile = std::ofstream(headerFile, std::ios::trunc);
    if (!outFile) {
        std::cout << "could not open generated header: " << headerFile.string()
                  << ": " << std::strerror(errno) << '\n';
        return false;
    }

    outFile << header.str();
    outFile.close();
    if (!outFile) {
        std::cout << "failed writing generated header: " << headerFile.string() << '\n';
        return false;
    }

    if (verbose) {
        std::cout << "written header: " << headerFile.string()
                  << " (" << entryCount << " entries)\n";
    }

    return true;
}

static const char* includeLanguages_C[] = {
    "C", "c", "C++", "c++", "cpp", "Cpp", "CPP"
};

static const char* includeLanguages_S[] = {
    "S", "s", "asm", "Asm", "ASM", "ca65", "CA65"
};

eLanguage GetIncludeLang(const char* token) {
    for (const char* comp : includeLanguages_C) {
        if (strcmp(token, comp) == 0) {
            return c;
        }
    }

    for (const char* comp : includeLanguages_S) {
        if (strcmp(token, comp) == 0) {
            return ca65;
        }
    }

    return noLang;
}
