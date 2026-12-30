#include <gtest/gtest.h>
#include <memory>
#include <optional>
#include <stdexcept>

#include "storage/Departures.hpp"
#include "storage/Identifier.hpp"
#include "storage/tests/Fixtures.hpp"
#include "types/Converter.hpp"

using fixtures::hello_hash;
using std::invalid_argument;
using std::make_shared;
using std::optional;
using storage::Departures;
using storage::Identifier;
using types::Converter;

namespace {

using Departure = Departures::Departure;

Identifier hello() {
    return {"sha256", hello_hash};
}

} // namespace

TEST(DeparturesTest, IncludesContentOnlyWhileItsDepartureLasts) {
    const auto departures = make_shared<Departures>();

    EXPECT_FALSE(departures->includes(hello()));

    {
        const Departure departure(departures, hello());

        EXPECT_TRUE(departures->includes(hello()));
        EXPECT_FALSE(departures->includes(Identifier::of(Converter::bytes_of("world"))));
    }

    EXPECT_FALSE(departures->includes(hello()));
}

TEST(DeparturesTest, IncludesContentUntilTheLastOfItsDeparturesEnds) {
    const auto departures = make_shared<Departures>();
    const Departure lasting(departures, hello());
    optional<Departure> brief;

    brief.emplace(departures, hello());
    brief.reset();

    EXPECT_TRUE(departures->includes(hello()));
}

TEST(DeparturesTest, ADepartureNeedsItsDepartures) {
    EXPECT_THROW(const Departure departure(nullptr, hello()), invalid_argument);
}
