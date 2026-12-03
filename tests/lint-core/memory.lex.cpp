// clang-format off
#include <memory>
struct S {
    S(const S &) = delete;
};
int *a() { return new int(1); }
void b(int *p) { delete p; }
auto c() { return std::make_unique<int>(1); }
std::shared_ptr<int> d;
