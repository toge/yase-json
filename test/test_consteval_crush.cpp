#include <catch2/catch_all.hpp>
#include <string>
#include <string_view>

#include "yase-json/consteval/crush.hpp"
#include "yase-json/crush.hpp"

#if __has_include(<frozenchars/literals.hpp>)
#include <frozenchars/literals.hpp>
#define YASE_JSON_TEST_HAS_FROZENCHARS_LITERALS 1
#endif

namespace {

template <yase_json::FixedString Input>
auto check_crush_parity() {
  constexpr auto crushed = yase_json::ct::crush<Input>();
  auto const runtime = yase_json::try_crush(std::string_view{Input});
  REQUIRE(runtime);
  REQUIRE(*runtime == crushed.sv());
  return crushed;
}

template <yase_json::FixedString Input>
auto check_roundtrip() {
  constexpr auto crushed = yase_json::ct::crush<Input>();
  constexpr auto uncrushed = yase_json::ct::uncrush<crushed>();
  static_assert(uncrushed.sv() == Input.sv());

  auto const runtime_uncrushed = yase_json::try_uncrush(crushed.sv());
  REQUIRE(runtime_uncrushed);
  REQUIRE(*runtime_uncrushed == std::string_view{Input});
  return crushed;
}

} // namespace

TEST_CASE("consteval crush matches official JSONCrush output", "[consteval_crush]") {
  SECTION("Empty string") {
    constexpr auto crushed = yase_json::ct::crush<"">();
    static_assert(crushed.sv() == "_");
    REQUIRE(check_crush_parity<"">().sv() == "_");
  }

  SECTION("Repeated JSON values") {
    constexpr auto input = yase_json::FixedString{R"({"a":"value", "b":"value", "c":"value", "d":"value"})"};
    constexpr auto crushed = yase_json::ct::crush<input>();
    static_assert(crushed.sv() == "('a*b*c*d-)*-, '-!'value'\001-*_");
    REQUIRE(check_crush_parity<input>().sv() == "('a*b*c*d-)*-, '-!'value'\001-*_");
  }

  SECTION("Nested JSON object and array") {
    constexpr auto input = yase_json::FixedString{R"({"students":[{"name":"Jack","age":17},{"name":"Jill","age":16}],"class":"math"})"};
    constexpr auto crushed = yase_json::ct::crush<input>();
    static_assert(crushed.sv() == "('students![*ack-7),*ill-6)]~class!'math')*('name!'J-'~age!1\001-*_");
    REQUIRE(check_crush_parity<input>().sv() == "('students![*ack-7),*ill-6)]~class!'math')*('name!'J-'~age!1\001-*_");
  }

  SECTION("Tie-breaking matches official JSONCrush order") {
    constexpr auto input = yase_json::FixedString{"ab:ab:ab:ab"};
    constexpr auto crushed = yase_json::ct::crush<input>();
    static_assert(crushed.sv() == "!!!ab!ab:\001!_");
    REQUIRE(check_crush_parity<input>().sv() == "!!!ab!ab:\001!_");
  }

  SECTION("Unicode exact output matches official JSONCrush") {
    constexpr auto input = yase_json::FixedString{R"({"emoji":"😀😀😀😀","word":"éééé"})"};
    constexpr auto crushed = yase_json::ct::crush<input>();
    static_assert(crushed.sv() == "('emoji!'****'~word!'--')*😀-éé\001-*_");
    REQUIRE(check_crush_parity<input>().sv() == "('emoji!'****'~word!'--')*😀-éé\001-*_");
  }

  SECTION("Surrogate-adjacent repeats match official JSONCrush") {
    constexpr auto input = yase_json::FixedString{R"({"mixed":"alpha😀alpha😀alpha"})"};
    constexpr auto crushed = yase_json::ct::crush<input>();
    static_assert(crushed.sv() == "('mixed!'**-')*-😀-alpha\001-*_");
    REQUIRE(check_crush_parity<input>().sv() == "('mixed!'**-')*-😀-alpha\001-*_");
  }

  SECTION("Nested repeated numeric sequences match official JSONCrush") {
    constexpr auto input = yase_json::FixedString{R"({"nested":{"arr":[1,2,3,1,2,3],"obj":{"a":1,"b":1}}})"};
    constexpr auto crushed = yase_json::ct::crush<input>();
    static_assert(crushed.sv() == "('nested!('arr![*,*]~obj!('a!1~b!1)))*1,2,3\001*_");
    REQUIRE(check_crush_parity<input>().sv() == "('nested!('arr![*,*]~obj!('a!1~b!1)))*1,2,3\001*_");
  }

  SECTION("no net size reduction is not replaced") {
    constexpr auto crushed = yase_json::ct::crush<"abcdefgabcdefg">();
    static_assert(crushed.sv() == "abcdefgabcdefg_");
    REQUIRE(check_crush_parity<"abcdefgabcdefg">().sv() == "abcdefgabcdefg_");
  }
}

TEST_CASE("consteval crush matches runtime regressions", "[consteval_crush]") {
  SECTION("Repeated replacement candidate keeps official output ordering") {
    constexpr auto input = yase_json::FixedString{R"({"k1":"abcabcabc","k2":"abcabcabc"})"};
    constexpr auto crushed = yase_json::ct::crush<input>();
    static_assert(crushed.sv() == "('k1*~k2*)*!'---'-abc\001-*_");
    REQUIRE(check_crush_parity<input>().sv() == "('k1*~k2*)*!'---'-abc\001-*_");
  }

  SECTION("Candidate rebuild path preserves exact current output") {
    constexpr auto input = yase_json::FixedString{R"({"nested":{"x":"abababab","y":"abababab"}})"};
    constexpr auto crushed = yase_json::ct::crush<input>();
    static_assert(crushed.sv() == "('nested!('x*~y*))*!'abababab'\001*_");
    REQUIRE(check_crush_parity<input>().sv() == "('nested!('x*~y*))*!'abababab'\001*_");
  }

  SECTION("U+0001 is removed like runtime") {
    constexpr auto input = yase_json::FixedString{"a\001b"};
    constexpr auto crushed = yase_json::ct::crush<input>();
    REQUIRE(crushed.sv().find('\001') == std::string_view::npos);
    REQUIRE(check_crush_parity<input>().sv() == yase_json::ct::crush<"ab">().sv());
  }
}

TEST_CASE("consteval crush and uncrush roundtrip", "[consteval_crush]") {
  SECTION("Simplest object") {
    (void)check_roundtrip<R"({"a":"x"})">();
  }

  SECTION("Repeated values") {
    (void)check_roundtrip<R"({"a":"value","b":"value","c":"value","d":"value"})">();
  }

  SECTION("Dictionary repeat regression") {
    (void)check_roundtrip<R"({"k":"abababab"})">();
  }

  SECTION("Empty object") {
    (void)check_roundtrip<R"({})">();
  }

  SECTION("Array") {
    (void)check_roundtrip<R"([1,2,3,1,2,3])">();
  }

  SECTION("Surrogate pair") {
    (void)check_roundtrip<R"({"a":"😀","b":"😀"})">();
  }

  SECTION("Whitespace preserved") {
    (void)check_roundtrip<R"({ "a" : "value", "b" : "value" })">();
  }
}

TEST_CASE("consteval uncrush accepts official JSONCrush output", "[consteval_crush]") {
  SECTION("Empty input") {
    constexpr auto uncrushed = yase_json::ct::uncrush<"_">();
    static_assert(uncrushed.sv().empty());
    auto const runtime = yase_json::try_uncrush("_");
    REQUIRE(runtime);
    REQUIRE(*runtime == uncrushed.sv());
  }

  SECTION("Repeated values") {
    constexpr auto crushed = yase_json::FixedString{"('a*b*c*d-)*-, '-!'value'\001-*_"};
    constexpr auto uncrushed = yase_json::ct::uncrush<crushed>();
    static_assert(uncrushed.sv() == R"({"a":"value", "b":"value", "c":"value", "d":"value"})");
    auto const runtime = yase_json::try_uncrush(crushed.sv());
    REQUIRE(runtime);
    REQUIRE(*runtime == uncrushed.sv());
  }
}

#ifdef YASE_JSON_TEST_HAS_FROZENCHARS_LITERALS
TEST_CASE("consteval crush accepts frozenchars::FrozenString NTTP", "[consteval_crush][frozenchars]") {
  using namespace frozenchars::literals;

  constexpr auto crushed = yase_json::ct::crush<R"({"a":"value","b":"value"})"_fs>();
  static_assert(crushed.sv() == yase_json::ct::crush<R"({"a":"value","b":"value"})">().sv());
  constexpr auto uncrushed = yase_json::ct::uncrush<crushed>();
  static_assert(uncrushed.sv() == R"({"a":"value","b":"value"})");
}
#endif
