#include <gtest/gtest.h>
#include <algorithm>
#include <chrono>
#include <cstddef>
#include <iomanip>
#include <ios>
#include <iterator>
#include <memory>
#include <sstream>
#include <stdexcept>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include "storage/HashPrefix.hpp"
#include "storage/Identifier.hpp"
#include "storage/SearchAnswers.hpp"
#include "storage/ShunnedContent.hpp"

using std::back_inserter;
using std::copy_if;
using std::invalid_argument;
using std::make_shared;
using std::ostringstream;
using std::setfill;
using std::setw;
using std::size_t;
using std::string;
using std::transform;
using std::vector;
using storage::HashPrefix;
using storage::Identifier;
using storage::SearchAnswers;
using storage::ShunnedContent;
using namespace std::chrono_literals;

namespace {

// storage.search_min_bits and storage.search_cache_ttl_seconds, as the
// Python node has them by default.
constexpr size_t min_bits = 24;
constexpr auto ttl = 5min;

// The SHA-256 hash that starts with digits, and is zeros after them.
string hash_of(const string& digits) {
    return digits + string(Identifier::longest_hash_digits() - digits.size(), '0');
}

// The identifier of the SHA-256 hash that starts with digits, and is zeros
// after them.
Identifier identifier_of(const string& digits) {
    return {"sha256", hash_of(digits)};
}

// value in hex, as many digits as width, with zeros before it.
string hex(size_t value, int width) {
    ostringstream text;

    text << std::hex << setw(width) << setfill('0') << value;
    return text.str();
}

// The hash of each of identifiers, in order.
vector<string> hashes(const vector<Identifier>& identifiers) {
    vector<string> found(identifiers.size());

    transform(identifiers.begin(), identifiers.end(), found.begin(),
              [](const Identifier& identifier) { return identifier.hash(); });
    return found;
}

// What a node holds, listed by what each hash begins with, as a store lists
// it. It remembers which prefixes it was asked for.
class Store {
public:
    explicit Store(vector<Identifier> held = {});

    void put(Identifier identifier);
    [[nodiscard]] SearchAnswers::FindHeld lister();
    [[nodiscard]] const vector<string>& asked() const noexcept;

private:
    vector<Identifier> m_held;
    vector<string> m_asked;

    [[nodiscard]] vector<Identifier> _begins_with(const HashPrefix& prefix);
};

Store::Store(vector<Identifier> held)
    : m_held(std::move(held)) {}

void Store::put(Identifier identifier) {
    m_held.push_back(std::move(identifier));
}

SearchAnswers::FindHeld Store::lister() {
    return [this](const HashPrefix& prefix) { return _begins_with(prefix); };
}

const vector<string>& Store::asked() const noexcept {
    return m_asked;
}

vector<Identifier> Store::_begins_with(const HashPrefix& prefix) {
    vector<Identifier> found;

    m_asked.push_back(prefix.to_string());
    copy_if(m_held.begin(), m_held.end(), back_inserter(found),
            [&prefix](const Identifier& identifier) {
        return 0 == identifier.hash().rfind(prefix.to_string(), 0);
    });
    return found;
}

// A clock that stands still until it is moved on.
class StoppedClock {
public:
    [[nodiscard]] SearchAnswers::ClockFunction function() const;
    void advance(SearchAnswers::Clock::duration duration);

private:
    SearchAnswers::Clock::time_point m_now;
};

SearchAnswers::ClockFunction StoppedClock::function() const {
    return [this] { return m_now; };
}

void StoppedClock::advance(SearchAnswers::Clock::duration duration) {
    m_now += duration;
}

// The answers to searches of store, at the time clock says.
SearchAnswers answers_of(Store& store, const StoppedClock& clock, size_t bits = min_bits) {
    return {store.lister(), bits, ttl, clock.function()};
}

// The answers to searches of store, at the time clock says, less what shunned
// names.
SearchAnswers answers_without(const ShunnedContent::Ptr& shunned, Store& store,
                              const StoppedClock& clock,
                              size_t most = SearchAnswers::default_max_identifiers) {
    return {store.lister(), min_bits, ttl, clock.function(), most, shunned};
}

// Whether SearchAnswers refuses held, ttl, and clock as invalid.
bool refused(const SearchAnswers::FindHeld& held, SearchAnswers::Milliseconds keep_for,
             const SearchAnswers::ClockFunction& clock) {
    try {
        (void)SearchAnswers(held, min_bits, keep_for, clock);
    } catch (const invalid_argument&) {
        return true;
    }

    return false;
}

} // namespace

// What shares the fewest bits that match comes last, and what shares fewer
// is left out (HttpApi §6).
TEST(SearchAnswersTest, HeldMatchesBestFirst) {
    constexpr size_t twelve_bits = 12;
    Store store({
        identifier_of("abc1ff"),
        identifier_of("abd"),
        identifier_of("abc124"),
        identifier_of("000"),
        identifier_of("abc123"),
    });
    const StoppedClock clock;
    auto answers = answers_of(store, clock, twelve_bits);

    const auto found = answers.answer(HashPrefix::parse("abc123"));

    EXPECT_EQ(hashes(found),
              (vector<string>{hash_of("abc123"), hash_of("abc124"), hash_of("abc1ff")}));
}

// A match need not share a whole digit more: abc3 shares 14 bits with
// abc1, abc4 only 13.
TEST(SearchAnswersTest, MinBitsNeedNotFillADigit) {
    constexpr size_t fourteen_bits = 14;
    Store store({identifier_of("abc4"), identifier_of("abc3"), identifier_of("abc123")});
    const StoppedClock clock;
    auto answers = answers_of(store, clock, fourteen_bits);

    const auto found = answers.answer(HashPrefix::parse("abc123"));

    EXPECT_EQ(hashes(found), (vector<string>{hash_of("abc123"), hash_of("abc3")}));
    EXPECT_EQ(store.asked(), (vector<string>{"abc"}));
}

// A prefix of fewer bits than a match must share is matched by all of it,
// and what matches as well is in order of its hash.
TEST(SearchAnswersTest, ShorterPrefixMatchesAllOfIt) {
    Store store({
        identifier_of("ab12"),
        identifier_of("ac"),
        identifier_of("ab"),
        identifier_of("a"),
    });
    const StoppedClock clock;
    auto answers = answers_of(store, clock);

    const auto found = answers.answer(HashPrefix::parse("ab"));

    EXPECT_EQ(hashes(found), (vector<string>{hash_of("ab"), hash_of("ab12")}));
    EXPECT_EQ(store.asked(), (vector<string>{"ab"}));
}

// abcdee shares 23 bits with abcdef, one too few.
TEST(SearchAnswersTest, NothingNearEnoughIsAnEmptyAnswer) {
    Store store({identifier_of("abcdee")});
    const StoppedClock clock;
    auto answers = answers_of(store, clock);

    const auto found = answers.answer(HashPrefix::parse(hash_of("abcdef")));

    EXPECT_TRUE(found.empty());
    EXPECT_EQ(store.asked(), (vector<string>{"abcdef"}));
}

// When a match must share less than a digit, the store is asked for each
// first digit that shares it: those of 8, 1000, that share two bits are
// 10xx.
TEST(SearchAnswersTest, LessThanADigitScansEachDigitThatMatches) {
    constexpr size_t two_bits = 2;
    Store none_store;
    Store two_store;
    const StoppedClock clock;
    auto none = answers_of(none_store, clock, 0);
    auto two = answers_of(two_store, clock, two_bits);

    (void)none.answer(HashPrefix::parse("8"));
    (void)two.answer(HashPrefix::parse("8"));

    EXPECT_EQ(none_store.asked(), (vector<string>{"0", "1", "2", "3", "4", "5", "6", "7",
                                                  "8", "9", "a", "b", "c", "d", "e",
                                                  "f"}));
    EXPECT_EQ(two_store.asked(), (vector<string>{"8", "9", "a", "b"}));
}

// Content stored after an answer was made is not listed until the answer
// has gone ttl unchanged (HttpApi §6).
TEST(SearchAnswersTest, KeptUntilUnchangedForTtl) {
    Store store({identifier_of("abcdef")});
    StoppedClock clock;
    auto answers = answers_of(store, clock);
    const auto prefix = HashPrefix::parse("abcdef");

    (void)answers.answer(prefix);
    store.put(identifier_of("abcdef1"));
    clock.advance(ttl - 1ms);
    const auto kept = answers.answer(prefix);
    clock.advance(1ms);
    const auto made_again = answers.answer(prefix);

    EXPECT_EQ(hashes(kept), (vector<string>{hash_of("abcdef")}));
    EXPECT_EQ(hashes(made_again),
              (vector<string>{hash_of("abcdef"), hash_of("abcdef1")}));
    EXPECT_EQ(store.asked().size(), 2U);
}

TEST(SearchAnswersTest, EachPrefixIsKeptForItsOwnTtl) {
    Store store({identifier_of("abcdef"), identifier_of("123456")});
    StoppedClock clock;
    auto answers = answers_of(store, clock);
    const auto first = HashPrefix::parse("abcdef");
    const auto second = HashPrefix::parse("123456");

    (void)answers.answer(first);
    clock.advance(ttl - 1ms);
    (void)answers.answer(second);
    clock.advance(1ms);
    (void)answers.answer(first);
    const auto kept = answers.answer(second);

    EXPECT_EQ(hashes(kept), (vector<string>{hash_of("123456")}));
    EXPECT_EQ(store.asked(), (vector<string>{"abcdef", "123456", "abcdef"}));
}

// What a peer names is ranked with what is held, and what does not match,
// abcde0, sharing 20 bits, is left out, as is what is named already.
TEST(SearchAnswersTest, WhatPeersNameIsAdded) {
    Store store({identifier_of("abcdef")});
    const StoppedClock clock;
    auto answers = answers_of(store, clock);
    const auto prefix = HashPrefix::parse("abcdef8");

    (void)answers.answer(prefix);
    answers.add(prefix,
                {identifier_of("abcde0"), identifier_of("abcdef8"), identifier_of("abcdef")});
    const auto found = answers.answer(prefix);

    EXPECT_EQ(hashes(found), (vector<string>{hash_of("abcdef8"), hash_of("abcdef")}));
    EXPECT_EQ(store.asked().size(), 1U);
}

TEST(SearchAnswersTest, AddingToNoAnswerMakesOne) {
    Store store({identifier_of("abcdef")});
    const StoppedClock clock;
    auto answers = answers_of(store, clock);
    const auto prefix = HashPrefix::parse("abcdef");

    answers.add(prefix, {identifier_of("abcdef8")});
    const auto found = answers.answer(prefix);

    EXPECT_EQ(hashes(found), (vector<string>{hash_of("abcdef"), hash_of("abcdef8")}));
    EXPECT_EQ(store.asked().size(), 1U);
}

// An answer is kept for ttl after it last changed, not after it was made.
TEST(SearchAnswersTest, AddingMoreKeepsItLonger) {
    Store store({identifier_of("abcdef")});
    StoppedClock clock;
    auto answers = answers_of(store, clock);
    const auto prefix = HashPrefix::parse("abcdef");

    (void)answers.answer(prefix);
    clock.advance(ttl - 1ms);
    answers.add(prefix, {identifier_of("abcdef8")});
    clock.advance(ttl - 1ms);
    const auto kept = answers.answer(prefix);
    clock.advance(1ms);
    const auto made_again = answers.answer(prefix);

    EXPECT_EQ(hashes(kept), (vector<string>{hash_of("abcdef"), hash_of("abcdef8")}));
    EXPECT_EQ(hashes(made_again), (vector<string>{hash_of("abcdef")}));
    EXPECT_EQ(store.asked().size(), 2U);
}

TEST(SearchAnswersTest, AddingNothingNewKeepsItNoLonger) {
    Store store({identifier_of("abcdef")});
    StoppedClock clock;
    auto answers = answers_of(store, clock);
    const auto prefix = HashPrefix::parse("abcdef");

    (void)answers.answer(prefix);
    clock.advance(ttl - 1ms);
    answers.add(prefix, {identifier_of("abcdef"), identifier_of("abcde0")});
    clock.advance(1ms);
    (void)answers.answer(prefix);

    EXPECT_EQ(store.asked().size(), 2U);
}

// A drop just stored is found at once, though an answer is kept (HttpApi
// §9.7), and later searches are given it too.
TEST(SearchAnswersTest, AfreshFindsWhatWasJustStored) {
    Store store({identifier_of("abcdef")});
    const StoppedClock clock;
    auto answers = answers_of(store, clock);
    const auto prefix = HashPrefix::parse("abcdef");

    (void)answers.answer(prefix);
    store.put(identifier_of("abcdef1"));
    const auto afresh = answers.answer_afresh(prefix);
    const auto kept = answers.answer(prefix);

    EXPECT_EQ(hashes(afresh), (vector<string>{hash_of("abcdef"), hash_of("abcdef1")}));
    EXPECT_EQ(kept, afresh);
    EXPECT_EQ(store.asked().size(), 2U);
}

// What peers named, which the node does not hold, stays in the answer.
TEST(SearchAnswersTest, AfreshKeepsWhatPeersNamed) {
    Store store({identifier_of("abcdef")});
    const StoppedClock clock;
    auto answers = answers_of(store, clock);
    const auto prefix = HashPrefix::parse("abcdef");

    answers.add(prefix, {identifier_of("abcdef8")});
    store.put(identifier_of("abcdef1"));
    const auto afresh = answers.answer_afresh(prefix);

    EXPECT_EQ(hashes(afresh),
              (vector<string>{hash_of("abcdef"), hash_of("abcdef1"), hash_of("abcdef8")}));
}

// Looking again is no change by itself, so what peers named is still let go
// once the answer has gone ttl unchanged.
TEST(SearchAnswersTest, AfreshFindingNothingNewKeepsItNoLonger) {
    Store store({identifier_of("abcdef")});
    StoppedClock clock;
    auto answers = answers_of(store, clock);
    const auto prefix = HashPrefix::parse("abcdef");

    answers.add(prefix, {identifier_of("abcdef8")});
    clock.advance(ttl - 1ms);
    const auto unchanged = answers.answer_afresh(prefix);
    clock.advance(1ms);
    const auto made_again = answers.answer_afresh(prefix);

    EXPECT_EQ(hashes(unchanged), (vector<string>{hash_of("abcdef"), hash_of("abcdef8")}));
    EXPECT_EQ(hashes(made_again), (vector<string>{hash_of("abcdef")}));
}

// What is named past the most an answer keeps is left out, the worst
// first: all share the prefix's four bits, so the last in order goes.
TEST(SearchAnswersTest, KeepsNoMoreThanItsMost) {
    constexpr int digits = 5;
    Store store;
    const StoppedClock clock;
    auto answers = answers_of(store, clock);
    const auto prefix = HashPrefix::parse("0");
    vector<Identifier> named;

    for (size_t index = 0; index <= SearchAnswers::default_max_identifiers; ++index) {
        named.push_back(identifier_of("0" + hex(index, digits)));
    }

    answers.add(prefix, named);
    const auto found = answers.answer(prefix);

    ASSERT_EQ(found.size(), SearchAnswers::default_max_identifiers);
    EXPECT_EQ(found.front().hash(), hash_of("000000"));
    EXPECT_EQ(found.back().hash(), hash_of("00ffff"));
}

TEST(SearchAnswersTest, KeepsNoMoreThanItIsGiven) {
    SearchAnswers answers(
        [](const HashPrefix&) {
        return vector{identifier_of("ab2"), identifier_of("ab0"), identifier_of("ab1")};
    },
        min_bits, ttl, &SearchAnswers::Clock::now, 2);

    EXPECT_EQ(answers.answer(HashPrefix::parse("ab")),
              (vector{identifier_of("ab0"), identifier_of("ab1")}));
}

// Whether the node holds it, or a peer names it (HttpApi §5.5).
TEST(SearchAnswersTest, ShunnedContentIsLeftOut) {
    Store store({identifier_of("abcdef"), identifier_of("abcdef1")});
    const StoppedClock clock;
    const auto shunned = make_shared<ShunnedContent>(
        vector{identifier_of("abcdef1"), identifier_of("abcdef2")});
    auto answers = answers_without(shunned, store, clock);
    const auto prefix = HashPrefix::parse("abcdef");

    const auto held = answers.answer(prefix);
    answers.add(prefix, {identifier_of("abcdef2"), identifier_of("abcdef3")});
    const auto added = answers.answer(prefix);
    const auto afresh = answers.answer_afresh(prefix);

    EXPECT_EQ(hashes(held), (vector<string>{hash_of("abcdef")}));
    EXPECT_EQ(hashes(added), (vector<string>{hash_of("abcdef"), hash_of("abcdef3")}));
    EXPECT_EQ(afresh, added);
}

// An answer kept from before content was shunned names it no more.
TEST(SearchAnswersTest, ContentShunnedSinceIsLeftOutOfAnAnswerKept) {
    Store store({identifier_of("abcdef"), identifier_of("abcdef1")});
    const StoppedClock clock;
    const auto shunned = make_shared<ShunnedContent>();
    auto answers = answers_without(shunned, store, clock);
    const auto prefix = HashPrefix::parse("abcdef");

    answers.add(prefix, {identifier_of("abcdef2")});
    shunned->shun(identifier_of("abcdef1"));
    const auto kept = answers.answer(prefix);
    shunned->shun(identifier_of("abcdef2"));
    const auto afresh = answers.answer_afresh(prefix);

    EXPECT_EQ(hashes(kept), (vector<string>{hash_of("abcdef"), hash_of("abcdef2")}));
    EXPECT_EQ(hashes(afresh), (vector<string>{hash_of("abcdef")}));
}

// Leaving it out is no change that keeps an answer longer.
TEST(SearchAnswersTest, ShunningKeepsAnAnswerNoLonger) {
    Store store({identifier_of("abcdef"), identifier_of("abcdef1")});
    StoppedClock clock;
    const auto shunned = make_shared<ShunnedContent>();
    auto answers = answers_without(shunned, store, clock);
    const auto prefix = HashPrefix::parse("abcdef");

    (void)answers.answer(prefix);
    clock.advance(ttl - 1ms);
    shunned->shun(identifier_of("abcdef1"));
    answers.add(prefix, {identifier_of("abcdef1")});
    clock.advance(1ms);
    (void)answers.answer(prefix);

    EXPECT_EQ(store.asked().size(), 2U);
}

// It takes the place of nothing else an answer could name.
TEST(SearchAnswersTest, ShunnedContentDoesNotCountTowardsTheMost) {
    Store store({identifier_of("abcdef"), identifier_of("abcdef1"), identifier_of("abcdef2")});
    const StoppedClock clock;
    const auto shunned = make_shared<ShunnedContent>(vector{identifier_of("abcdef")});
    auto answers = answers_without(shunned, store, clock, 2);

    const auto found = answers.answer(HashPrefix::parse("abcdef"));

    EXPECT_EQ(hashes(found), (vector<string>{hash_of("abcdef1"), hash_of("abcdef2")}));
}

// Several threads searching and adding at once, which ThreadSanitizer
// checks, lose nothing any of them added.
TEST(SearchAnswersTest, SearchesFromManyThreads) {
    constexpr size_t thread_count = 4;
    constexpr size_t adds_per_thread = 50;
    constexpr int digits = 4;
    SearchAnswers answers([](const HashPrefix&) { return vector<Identifier>(); }, min_bits,
                          ttl);
    const auto prefix = HashPrefix::parse("abcdef");
    vector<std::thread> threads;

    threads.reserve(thread_count);

    for (size_t thread_index = 0; thread_index < thread_count; ++thread_index) {
        threads.emplace_back([&, thread_index] {
            for (size_t index = 0; index < adds_per_thread; ++index) {
                const auto added = (thread_index * adds_per_thread) + index;

                answers.add(prefix, {identifier_of("abcdef" + hex(added, digits))});
                (void)answers.answer(prefix);
            }
        });
    }

    for (auto& thread : threads) {
        thread.join();
    }

    EXPECT_EQ(answers.answer(prefix).size(), thread_count * adds_per_thread);
}

TEST(SearchAnswersTest, MissingFunctionsOrNoTtlAreRefused) {
    const SearchAnswers::FindHeld held = [](const HashPrefix&) { return vector<Identifier>(); };
    const SearchAnswers::ClockFunction clock = SearchAnswers::Clock::now;

    EXPECT_TRUE(refused(SearchAnswers::FindHeld(), ttl, clock));
    EXPECT_TRUE(refused(held, ttl, SearchAnswers::ClockFunction()));
    EXPECT_TRUE(refused(held, 0ms, clock));
    EXPECT_TRUE(refused(held, -1ms, clock));
    EXPECT_FALSE(refused(held, 1ms, clock));
}
