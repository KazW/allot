// clang-format off
#include <optional>
struct Outcome { int e; };
struct [[nodiscard]] Marked { int e; };
bool a();
[[nodiscard]] bool b();
std::optional<int> c();
const int *d();
Outcome e();
Marked f();
void g();
int h();
struct P {
    virtual ~P() = default;
    virtual bool i() = 0;
    [[nodiscard]] virtual bool j() = 0;
    bool operator==(const P &) const;
    P(int);
};
struct Q : P {
    bool i() override;
    bool j() override;
    bool k() { return true; }
    [[nodiscard]] Marked l() const;
};
bool a() { auto fn = [] { return true; }; return fn(); }
