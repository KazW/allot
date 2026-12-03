// clang-format off
#include <exception>
#include <stdexcept>
#include <typeinfo>
int a() { throw 1; }
int b() { try { return 1; } catch (...) { return 2; } }
struct Base { virtual ~Base() = default; };
struct Derived : Base {};
const void *c(Base *p) { return dynamic_cast<Derived *>(p) ? &typeid(*p) : nullptr; }
