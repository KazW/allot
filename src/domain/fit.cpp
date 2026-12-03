#include "domain/fit.h"

#include "domain/contract.h"

#include <map>
#include <string>

double Fit::percentFor(const std::string &family, double units, const Prices &prices) const {
    const auto known = perUnit.find(family);
    if (known != perUnit.end())
        return known->second * units;
    // A family the fit hasn't seen is scaled from the ones it has by API price,
    // so a price is a divisor: the provider's declarations are above zero.
    ALLOT_EXPECT(prices.fallback > 0);
    double ratio = 0;
    double weight = 0;
    for (const auto &[seen, rate] : perUnit) {
        ALLOT_EXPECT(prices.of(seen) > 0);
        ratio += rate / prices.of(seen);
        weight += 1;
    }
    return (weight > 0 ? ratio / weight : 0) * prices.of(family) * units;
}
