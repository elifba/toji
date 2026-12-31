#include "command.hh"
#include <algorithm>
#include <array>
#include <cctype>
#include <cerrno>
#include <csignal>
#include <cstdlib>
#include <fcntl.h>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <optional>
#include <set>
#include <sys/stat.h>
#include <unistd.h>
#include <utility>

namespace toji::cli {
static volatile std::sig_atomic_t interrupted = 0;
static void interrupt(int signal) { interrupted = signal; }
void check_interrupt()
{
    if (interrupted)
        throw Interrupt();
}

Session make_session() { return Session(check_interrupt); }

std::string pointer(std::string_view key)
{
    std::string result;
    result.reserve(key.size());
    for (const char c : key) {
        if (c == '~')
            result += "~0";
        else if (c == '/')
            result += "~1";
        else
            result.push_back(c);
    }
    return result;
}

namespace {
    std::optional<std::uint32_t> decode_utf8(std::string_view input, std::size_t& pos)
    {
        const auto lead = static_cast<unsigned char>(input[pos]);
        std::uint32_t cp = 0;
        std::size_t need = 0;
        if ((lead & 0xe0U) == 0xc0U) {
            cp = lead & 0x1fU;
            need = 1;
        } else if ((lead & 0xf0U) == 0xe0U) {
            cp = lead & 0x0fU;
            need = 2;
        } else if ((lead & 0xf8U) == 0xf0U) {
            cp = lead & 0x07U;
            need = 3;
        } else {
            return std::nullopt;
        }
        if (input.size() - pos <= need)
            return std::nullopt;
        for (std::size_t k = 1; k <= need; ++k) {
            const auto cont = static_cast<unsigned char>(input[pos + k]);
            if ((cont & 0xc0U) != 0x80U)
                return std::nullopt;
            cp = (cp << 6U) | (cont & 0x3fU);
        }
        const std::uint32_t min_cp = need == 1 ? 0x80U : (need == 2 ? 0x800U : 0x10000U);
        if (cp < min_cp || cp > 0x10ffffU || (cp >= 0xd800U && cp <= 0xdfffU))
            return std::nullopt;
        pos += 1 + need;
        return cp;
    }

    [[noreturn]] void throw_open_error(int err, const char* what)
    {
        check_interrupt();
        if (err == ELOOP)
            throw std::runtime_error(std::string(what) + " must not follow symlinks.");
        if (err == ENOENT)
            throw std::runtime_error(std::string(what) + " does not exist.");
        if (err == ENOTDIR)
            throw std::runtime_error(std::string(what) + " is not a directory.");
        if (err == EACCES)
            throw std::runtime_error(std::string("Permission denied opening ") + what + ".");
        throw std::runtime_error(std::string("Cannot open ") + what + ".");
    }

    int open_retry(const char* path, int flags, const char* what)
    {
        for (;;) {
            check_interrupt();
            const int fd = ::open(path, flags);
            if (fd >= 0)
                return fd;
            if (errno == EINTR)
                continue;
            throw_open_error(errno, what);
        }
    }

    int openat_retry(int dirfd, const char* path, int flags, const char* what)
    {
        for (;;) {
            check_interrupt();
            const int fd = ::openat(dirfd, path, flags);
            if (fd >= 0)
                return fd;
            if (errno == EINTR)
                continue;
            throw_open_error(errno, what);
        }
    }

    class Descriptor {
    public:
        explicit Descriptor(int value) noexcept
            : value(value)
        {
        }
        Descriptor(const Descriptor&) = delete;
        Descriptor& operator=(const Descriptor&) = delete;
        ~Descriptor()
        {
            if (value >= 0)
                close(value);
        }
        int value;
    };
}

void identifier(const std::string& text, std::string_view code)
{
    detail::require(text.size() <= 4096, "JSON string exceeds 4096 bytes.", "limit-exceeded");
    detail::require(!text.empty(), "An ID must not be empty.", code);
    std::size_t position = 0;
    while (position < text.size()) {
        const auto byte = static_cast<unsigned char>(text[position]);
        if (byte < 0x80U) {
            detail::require(byte >= 32U && byte != 127U, "An ID contains a control character.", code);
            ++position;
            continue;
        }
        const auto cp = decode_utf8(text, position);
        if (!cp)
            detail::fail("Invalid Unicode.", code);
        detail::require(*cp > 159U, "An ID contains a control character.", code);
    }
}

std::string read(const std::string& path, std::size_t limit)
{
    if (path.find('\0') != path.npos)
        throw std::runtime_error("Input path contains a null byte.");
    check_interrupt();
    std::ifstream file;
    std::string result;
    if (path != "-") {
        struct stat info {};
        if (stat(path.c_str(), &info) == 0 && S_ISREG(info.st_mode)) {
            if (info.st_size > 0 && static_cast<std::size_t>(info.st_size) > limit)
                throw toji::Error("limit-exceeded", "Input exceeds its byte limit.");
            if (info.st_size > 0)
                result.reserve(static_cast<std::size_t>(info.st_size));
        }
        file.open(path, std::ios::binary);
    }
    check_interrupt();
    std::istream& input = path == "-" ? std::cin : file;
    if (!input.good())
        throw std::runtime_error("Cannot open input " + json::quote(path) + ".");
    std::array<char, 65536> buffer {};
    while (input.read(buffer.data(), buffer.size()) || input.gcount()) {
        check_interrupt();
        auto count = static_cast<std::size_t>(input.gcount());
        if (count > limit - result.size())
            throw toji::Error("limit-exceeded", "Input exceeds its byte limit.");
        result.append(buffer.data(), count);
    }
    check_interrupt();
    if (!input.eof())
        throw std::runtime_error("Cannot read input " + json::quote(path) + ".");
    return result;
}

std::map<std::string, std::string> bindings(const std::string& path)
{
    auto parsed = request_at("", [&] { return json::parse(read(path, json_limit), "request", json_limit); });
    const auto& definitions = request_at("", [&] { return parsed.as_object(); });
    detail::require(definitions.size() <= input_limit, "Inputs exceed 32.", "limit-exceeded");
    std::map<std::string, std::string> result;
    for (const auto& [id, value] : definitions) {
        auto file = request_at("/" + pointer(id), [&] {
            identifier(id, "invalid-request");
            return value.as_string();
        });
        if (file == "-")
            throw std::runtime_error("PDF bindings require file paths.");
        result.emplace(id, std::move(file));
    }
    return result;
}

std::string read_at(const std::string& root, const std::string& file, std::size_t limit)
{
    check_interrupt();
    if (root.find('\0') != root.npos || file.find('\0') != file.npos)
        throw std::runtime_error("Input path contains a null byte.");
    auto path = std::filesystem::path(file);
    if (path.empty() || path.is_absolute() || file.find_first_of("\\:") != file.npos)
        throw std::runtime_error("Input lookup requires a relative path ID. Use --inputs for this ID.");
    auto directory_path = path.parent_path();
    for (const auto& component : path)
        if (component.empty() || component == "." || component == "..")
            throw std::runtime_error("Input lookup rejects empty, . and .. path components. Use --inputs for this ID.");
    if (file.find("//") != file.npos)
        throw std::runtime_error("Input lookup rejects empty path components. Use --inputs for this ID.");
    auto suffix = file.substr(file.size() >= 4 ? file.size() - 4 : 0);
    std::transform(suffix.begin(), suffix.end(), suffix.begin(),
        [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    if (suffix != ".pdf")
        path += ".pdf";
    Descriptor directory(open_retry(root.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC, "recipe root"));
    for (const auto& component : directory_path) {
        Descriptor next(openat_retry(
            directory.value, component.c_str(), O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC, "recipe directory"));
        std::swap(directory.value, next.value);
    }
    Descriptor input(openat_retry(
        directory.value, path.filename().c_str(), O_RDONLY | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC, "recipe Input"));
    struct stat info {};
    if (fstat(input.value, &info) != 0 || !S_ISREG(info.st_mode))
        throw std::runtime_error("Recipe Inputs must be regular files.");
    if (info.st_size > 0 && static_cast<std::size_t>(info.st_size) > limit)
        throw toji::Error("limit-exceeded", "Input exceeds its byte limit.");
    std::string result;
    if (info.st_size > 0)
        result.reserve(static_cast<std::size_t>(info.st_size));
    std::array<char, 65536> buffer {};
    for (;;) {
        check_interrupt();
        auto count = ::read(input.value, buffer.data(), buffer.size());
        if (count < 0 && errno == EINTR)
            continue;
        if (count < 0)
            throw std::runtime_error("Cannot read recipe Input.");
        if (count == 0)
            break;
        auto size = static_cast<std::size_t>(count);
        if (size > limit - result.size())
            throw toji::Error("limit-exceeded", "Input exceeds its byte limit.");
        result.append(buffer.data(), size);
    }
    check_interrupt();
    return result;
}

void check_directory(const std::string& root)
{
    if (root.empty() || root.find('\0') != root.npos)
        throw std::runtime_error("Recipe root must be an existing directory.");
    Descriptor directory(open_retry(root.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC, "recipe root"));
}

static bool valid_output_path(const std::string& path)
{
    if (path.empty() || path == "-")
        return false;
    auto filename = std::filesystem::path(path).filename();
    return !filename.empty() && filename != "." && filename != "..";
}

// POSIX no-clobber installation: the result appears only after a complete write.
class Output {
public:
    explicit Output(const std::string& destination)
        : destination(destination)
    {
        check_interrupt();
        if (!valid_output_path(destination))
            throw std::runtime_error("An explicit output file is required.");
        auto path = std::filesystem::path(destination);
        auto parent = path.parent_path();
        if (parent.empty())
            parent = ".";
        temporary = (parent / ".toji-XXXXXX").string();
        descriptor = mkstemp(temporary.data());
        if (descriptor < 0) {
            check_interrupt();
            throw std::runtime_error("Cannot create output temporary file.");
        }
    }
    Output(const Output&) = delete;
    Output& operator=(const Output&) = delete;
    ~Output()
    {
        if (descriptor >= 0)
            close(descriptor);
        if (!temporary.empty())
            unlink(temporary.c_str());
    }
    void install(const std::string& bytes, std::string_view suffix = {})
    {
        auto write_all = [&](std::string_view chunk) {
            std::size_t position = 0;
            while (position < chunk.size()) {
                check_interrupt();
                auto n = ::write(descriptor, chunk.data() + position, chunk.size() - position);
                if (n < 0 && errno == EINTR)
                    continue;
                if (n <= 0)
                    throw std::runtime_error("Cannot write output.");
                position += static_cast<std::size_t>(n);
            }
        };
        write_all(bytes);
        if (!suffix.empty())
            write_all(suffix);
        while (fsync(descriptor) != 0) {
            check_interrupt();
            if (errno != EINTR)
                throw std::runtime_error("Cannot flush output.");
        }
        auto file = std::exchange(descriptor, -1);
        if (close(file) != 0) {
            check_interrupt();
            throw std::runtime_error("Cannot close output.");
        }
        check_interrupt();
        if (link(temporary.c_str(), destination.c_str()) != 0) {
            check_interrupt();
            throw std::runtime_error(errno == EEXIST ? "Output already exists." : "Cannot install output.");
        }
        if (unlink(temporary.c_str()) == 0)
            temporary.clear();
    }

private:
    std::string destination, temporary;
    int descriptor {-1};
};

void install(const std::string& path, const std::string& bytes, std::string_view suffix)
{
    Output(path).install(bytes, suffix);
}

void signals()
{
    struct sigaction action = {};
    action.sa_handler = interrupt;
    sigemptyset(&action.sa_mask);
    if (sigaction(SIGINT, &action, nullptr) != 0 || sigaction(SIGTERM, &action, nullptr) != 0)
        throw std::runtime_error("Cannot install interruption handlers.");
    action.sa_handler = SIG_IGN;
    if (sigaction(SIGPIPE, &action, nullptr) != 0)
        throw std::runtime_error("Cannot install stdout failure handler.");
}

void Arguments::validate(
    std::initializer_list<std::string_view> required, std::initializer_list<std::string_view> optional) const
{
    std::set<std::string_view> allowed(required);
    allowed.insert(optional);
    const std::set<std::string_view> files {
        "--overrides", "--ids", "--pages", "--inputs", "--declaration", "--preview"};
    std::size_t stdin_count = input == "-" ? 1 : 0;
    for (const auto& key : required)
        if (!options.contains(std::string(key)))
            throw std::runtime_error("Missing option: " + std::string(key));
    for (const auto& [key, path] : options) {
        if (!allowed.contains(key))
            throw std::runtime_error("Unexpected option: " + key);
        if (key == "--output") {
            if (!valid_output_path(path))
                throw std::runtime_error("An explicit output file is required.");
        } else if (path == "-" && files.contains(key))
            ++stdin_count;
    }
    if (stdin_count > 1)
        throw std::runtime_error("Only one input can use stdin.");
}

void changed(const Arguments& args, const std::string& pdf)
{
    install(args.options.at("--output"), pdf);
    std::cout << "{\"ok\":true}\n";
}
}
