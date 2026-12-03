#include "domain/usage.h"

#include "domain/contract.h"

Tokens &Tokens::operator+=(const Tokens &other) {
    // Adding a tally to itself would double it: callers sum different ones.
    ALLOT_EXPECT(this != &other);
    input += other.input;
    output += other.output;
    cacheWrite5m += other.cacheWrite5m;
    cacheWrite1h += other.cacheWrite1h;
    cacheRead += other.cacheRead;
    return *this;
}

double Tokens::units() const {
    return static_cast<double>(input) + (5.0 * static_cast<double>(output)) + (1.25 * static_cast<double>(cacheWrite5m))
           + (2.0 * static_cast<double>(cacheWrite1h)) + (0.1 * static_cast<double>(cacheRead));
}
