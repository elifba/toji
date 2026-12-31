#ifndef TOJI_SESSION_HH
#define TOJI_SESSION_HH

#include <cstdint>
#include <optional>
#include <string>

namespace toji::cli {
class Session {
public:
    Session();
    ~Session();
    Session(const Session&) = delete;
    Session& operator=(const Session&) = delete;

    void open(const std::string& pdf);
    std::string declaration(const std::string& bytes, const std::optional<std::string>& preview);
    std::string imprint(const std::string& pdf, const std::string& layout);
    bool has_manifest() const;
    std::string describe();
    std::string style(const std::string& changes, const std::string& reset = "[]");
    std::string reset(const std::optional<std::string>& ids);
    std::string extract(const std::string& pages);
    void input(const std::string& id, const std::string& bytes);
    std::string recipe_inputs(const std::string& recipe);
    std::string resolve(const std::string& recipe, bool force);
    std::string compose(const std::string& plan);
    std::string provenance() const;

private:
    void check() const;
    std::string result() const;
    std::uint64_t handle;
    std::uint32_t document {};
};
}
#endif
