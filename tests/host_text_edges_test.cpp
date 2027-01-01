// SPDX-License-Identifier: GPL-3.0-or-later
#include "AiControlJson.h"
#include "GuestNameText.h"
#include "BugReportUrl.h"
#include <cstdio>

int main()
{
    using namespace pom2;
    using namespace pom2::aijson;
    int failures = 0;
    auto check = [&](bool ok, const char* what) {
        if (!ok) { std::printf("FAIL %s\n", what); ++failures; }
    };
    bool flag = false;
    check(!jsonOptionalBoolOk(R"({"flag":"true"})", "flag", flag) && !flag, "boolean literal");
    check(jsonOptionalBoolOk(R"({"flag":true})", "flag", flag) && flag, "true");
    check(jsonGetString(R"({"meta":{"a":1,"path":"inner"},"path":"outer"})", "path") == "outer", "nested keys");
    check(queryParam("na%6De=A%26B%3Dc&next=x", "name") == "A&B=c", "encoded query");
    std::vector<uint8_t> bytes{9};
    check(!hexToBytes("00XX", bytes) && bytes == std::vector<uint8_t>{9}, "partial hex");
    check(jsonGetString(R"({"text":"cut)", "text").empty(), "truncated text");
    check(jsonGetString(R"({"text":"A\qB"})", "text").empty(), "unknown escape");
    long n = 99;
    check(!jsonGetInt(R"({"n":12 xyz})", "n", n) && n == 99, "trailing integer token");
    check(jsonGetString("{\"text\":\"a\nb\"}", "text").empty(), "raw newline");

    const auto body = bugReportBody("v", "e", "m", "d", {{"key","last"}});
    check(bugReportBody("v","e","m","d",{{"key","last"}},body.size()) == body, "last fact at limit");
    check(bugReportBody("v","e","m","d",{{"k",std::string(500,'x')}},body.size()).size() <= body.size(),
          "cut note exceeds limit");
    check(bugReportUrl("v","e",std::string(9000,'*'),"d").size() < 8192, "oversize header");
    check(hostSafeLeafName("CONOUT$.txt") == "_CONOUT$.txt", "console alias");
    check(hostSafeLeafName(u8"LPT².txt") == u8"_LPT².txt", "superscript device");
    check(hostSafeLeafName("demo. ").back() == '_', "trailing dot or space");
    return failures != 0;
}
