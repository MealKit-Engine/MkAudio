// Tables as spreadsheets write them (Csv.cpp)
#include "TestKit.h"

#include "mkaudio/Csv.h"

#include <string>
#include <vector>

using namespace mkaudio;

namespace {

using Rows = std::vector<std::vector<std::string>>;

Rows read(const std::string& text) {
    Rows rows;
    std::string error;
    CHECK(parseCsv(text, rows, error) && error.empty());
    return rows;
}
bool refused(const std::string& text, const char* why) {
    Rows rows{{"old"}};
    std::string error;
    return !parseCsv(text, rows, error) && rows.empty() && error.find(why) != std::string::npos;
}

void testReading() {
    CHECK(read("").empty() && read("\xEF\xBB\xBF").empty() && read("\r\n\n").empty());
    CHECK((read("id,text\na,b\n") == Rows{{"id", "text"}, {"a", "b"}}));
    CHECK((read("\xEF\xBB\xBFid,text\r\na,\r\n\r\n,b") == Rows{{"id", "text"}, {"a", ""}, {"", "b"}}));
    CHECK((read("id;text\na;1,5\n") == Rows{{"id", "text"}, {"a", "1,5"}}));
    CHECK((read("id\ttext\na\tb;c,d\n") == Rows{{"id", "text"}, {"a", "b;c,d"}}));
    CHECK((read("\"a,b,c\";d\n1;2") == Rows{{"a,b,c", "d"}, {"1", "2"}})); // those in quotes don't count
    CHECK((read("id,text\na,\"one\r\ntwo, \"\"three\"\"\"\n") == Rows{{"id", "text"}, {"a", "one\ntwo, \"three\""}}));
    CHECK((read("one\n\"\"\ntwo\n") == Rows{{"one"}, {""}, {"two"}}));
    CHECK((read("id,text\na,say \"hi\" now\n") == Rows{{"id", "text"}, {"a", "say \"hi\" now"}})); // a quote inside is only a quote
    // What csvText puts in front of a formula goes, an apostrophe of the text stays
    CHECK((read("'=1+1,'-No.,''Tis,'Tis late,'\n") == Rows{{"=1+1", "-No.", "'Tis", "'Tis late", "'"}}));

    CHECK(refused("a,b\nc,\"d\n", "line 2"));
    CHECK(refused("a,b\n\"x\ny\",1\nc,\"d\ne", "line 4"));
    CHECK(refused("a,\xB0\xA1\n", "UTF-8") && refused("\xFF\xFE" "a", "UTF-8") && refused("a\xC0\xAF", "UTF-8") && refused("\xED\xA0\x80", "UTF-8") && refused("ab\xE3\x81", "UTF-8"));
    CHECK((read("\xEC\x95\x88\xEB\x85\x95,\xF0\x9F\x98\x80\n") == Rows{{"\xEC\x95\x88\xEB\x85\x95", "\xF0\x9F\x98\x80"}}));
}

void testWriting() {
    CHECK(csvText({{"a", "b c"}, {"=1", "-x"}}) == "\xEF\xBB\xBF" "a,b c\r\n'=1,'-x\r\n");
    CHECK(csvText({{"a;b", "say \"hi\""}, {""}}) == "\xEF\xBB\xBF" "\"a;b\",\"say \"\"hi\"\"\"\r\n\"\"\r\n");
    const Rows all = {{"id", "text;en", "text\tko"}, {"=SUM(A1)", "+1", "-No."}, {"@home", "'Tis", "'-x"}, {"''", "'", "\ttab"}, {"\nline", "a\nb", ","}, {"", "", ""}, {" space ", "\"", "\"\""},
                      {"\xEC\x95\x88\xEB\x85\x95", "one", "two"}, {"short"}, {""}};
    CHECK(read(csvText(all)) == all);
    Rows many;
    for (int i = 0; i < 10000; ++i) many.push_back({"line." + std::to_string(i), "- \"" + std::to_string(i) + "\", he said", "", "a\nb"});
    CHECK(read(csvText(many)) == many);
}

} // namespace

void csvTests() {
    testReading();
    testWriting();
}
