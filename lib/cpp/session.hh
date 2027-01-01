#ifndef TOJI_SESSION_HH
#define TOJI_SESSION_HH

#include <cstdint>
#include <optional>
#include <string>

namespace toji::detail {
class Session {
public:
    Session();
    ~Session();
    Session(const Session&) = delete;
    Session& operator=(const Session&) = delete;

    std::string declaration(const std::string& bytes, const std::optional<std::string>& preview);
    std::string prepare(const std::string& pdf, const std::string& layout);

private:
    void check_runtime() const;
    void check() const;
    std::string copy(bool provenance) const;
    std::string result() const;

    std::uint64_t handle_ {0};
};
}
#endif
