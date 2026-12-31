#ifndef TOJI_SESSION_HH
#define TOJI_SESSION_HH

#include <cstdint>
#include <optional>
#include <string>

namespace toji::detail {
class Session {
public:
    using InterruptCheck = void (*)();

    explicit Session(InterruptCheck interrupt_check = nullptr);
    ~Session();
    Session(const Session&) = delete;
    Session& operator=(const Session&) = delete;

    void open(const std::string& pdf);
#ifdef TOJI_HAS_IMPRINTER
    std::string declaration(const std::string& bytes, const std::optional<std::string>& preview);
    std::string imprint(const std::string& pdf, const std::string& layout);
#endif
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
    void check_runtime() const;
    void check() const;
    std::string copy(bool provenance) const;
    std::string result() const;

    InterruptCheck interrupt_check_ {nullptr};
    std::uint64_t handle_ {0};
    std::uint32_t document_ {0};
};
}
#endif
