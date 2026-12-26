// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// The files domain on the build machine (src/runtime/files): safe saves replace whole files and read them back; INI
// documents keep every byte they do not change and edit only what they are asked to; JSON documents parse, read, change
// and write as RFC 8259 and json.hpp say; both save through a temporary file and load back; zip archives written here
// read in Python's zipfile and the other way round, extract whole, and refuse bad checksums, paths and names before
// writing; the C APIs reach the same code. Python 3 is needed for the zip interoperability checks. Each check prints "files_host: PASS name" or
// "files_host: FAIL name" with what it got; the exit status is the number of failures.

#include <cmath>
#include <cstdlib>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <unistd.h>
#include <vector>
#include <xodk/runtime/files/ini.h>
#include <xodk/runtime/files/ini.hpp>
#include <xodk/runtime/files/json.h>
#include <xodk/runtime/files/json.hpp>
#include <xodk/runtime/files/safe_save.h>
#include <xodk/runtime/files/safe_save.hpp>
#include <xodk/runtime/files/zip.h>
#include <xodk/runtime/files/zip.hpp>

using namespace xodk::runtime::files;

namespace {

int failures = 0;

void Check(const std::string &name, const std::string &got, const std::string &wanted)
{
    if (got == wanted) {
        std::printf("files_host: PASS %s\n", name.c_str());
        return;
    }
    failures++;
    std::printf("files_host: FAIL %s\n--- got:\n%s\n--- wanted:\n%s\n", name.c_str(), got.c_str(), wanted.c_str());
}

void Check(const std::string &name, bool passed)
{
    Check(name, passed ? "yes" : "no", "yes");
}

std::string Join(const std::vector<std::string> &items)
{
    std::string joined;
    for (const std::string &item : items)
        joined += (joined.empty() ? "" : "|") + item;
    return joined;
}

// The document's text after an edit, or the edit's failure.
std::string TextAfter(ini::Result result, const ini::Document &document)
{
    return result == ini::Result::SUCCESS ? document.WriteText() : std::string("error: ") + ini::DescribeResult(result);
}

std::string TextAfter(bool changed, const ini::Document &document)
{
    return changed ? document.WriteText() : std::string("error: nothing changed");
}

// A folder of its own under the system's temporary folder, removed at the end.
std::filesystem::path MakeFolder()
{
    std::filesystem::path folder = std::filesystem::temp_directory_path() / ("files_host_" + std::to_string(getpid()));
    std::filesystem::remove_all(folder);
    std::filesystem::create_directories(folder);
    return folder;
}

std::string ReadWhole(const std::filesystem::path &path)
{
    std::ifstream file(path, std::ios::binary);
    std::stringstream contents;
    contents << file.rdbuf();
    return contents.str();
}

// --- INI: the bytes stay

// A settings file in OXOS's shape, with what people write by hand: comments in both styles, an inline comment, CRLF
// endings, keys before the first section, a launch redirect, an odd line, no line ending at the very end.
const std::string OXOS_SETTINGS = "; OXOS settings\r\n"
                                  "# edited by hand\r\n"
                                  "version = 3\r\n"
                                  "\r\n"
                                  "[Boot]\r\n"
                                  "dashboard_1 = C:\\OXOS\\apps\\xodk_dash.xbe\r\n"
                                  "dashboard_2 = E:\\Dash\\default.xbe   ; the old one\r\n"
                                  "launch = D:\\a.xbe >> E:\\b.xbe\r\n"
                                  "  this line means nothing\r\n"
                                  "\r\n"
                                  "[extensions]\r\n"
                                  "enabled = yes\r\n"
                                  "path = a;b\r\n"
                                  "colour = #ff0000";

void CheckIniRoundTrip()
{
    Check("a file reads back to the same bytes", ini::Document::ParseText(OXOS_SETTINGS).WriteText(), OXOS_SETTINGS);
    std::string withMark = "\xEF\xBB\xBF[a]\nkey = value\n";
    ini::Document marked = ini::Document::ParseText(withMark);
    Check("a byte order mark stays", marked.WriteText(), withMark);
    Check("a byte order mark is not part of the first line", marked.GetStringValue("a", "key", "missing"), "value");
    std::string mixed = "a = 1\r\nb = 2\nc = 3\r\n";
    Check("mixed line endings stay", ini::Document::ParseText(mixed).WriteText(), mixed);
    std::string longLine = "[long]\nvalue = " + std::string(100000, 'x') + "\n";
    ini::Document longDocument = ini::Document::ParseText(longLine);
    Check("a very long line stays", longDocument.WriteText() == longLine);
    Check("a very long value reads", longDocument.GetStringValue("long", "value", "").size() == 100000);
    Check("an empty file", ini::Document::ParseText("").WriteText(), "");
    Check("blank lines only", ini::Document::ParseText("\n\n\r\n").WriteText(), "\n\n\r\n");
}

void CheckIniReading()
{
    ini::Document settings = ini::Document::ParseText(OXOS_SETTINGS);
    Check("a key before the first section", settings.GetStringValue("", "version", "missing"), "3");
    Check("section and key names in any case", settings.GetStringValue("boot", "DASHBOARD_1", "missing"), "C:\\OXOS\\apps\\xodk_dash.xbe");
    Check("an inline comment is not the value", settings.GetStringValue("Boot", "dashboard_2", "missing"), "E:\\Dash\\default.xbe");
    Check("a launch redirect is one value", settings.GetStringValue("Boot", "launch", "missing"), "D:\\a.xbe >> E:\\b.xbe");
    Check("a ';' without a space before it is part of the value", settings.GetStringValue("extensions", "path", "missing"), "a;b");
    Check("a '#' after the '=' is part of the value", settings.GetStringValue("extensions", "colour", "missing"), "#ff0000");
    Check("a missing key gives the fallback", settings.GetStringValue("Boot", "dashboard_3", "none"), "none");
    Check("a missing section gives nothing", !settings.GetValue("nowhere", "version").has_value());
    Check("a section's key is not the top's", !settings.GetValue("", "enabled").has_value());
    Check("the sections", Join(settings.ListSectionNames()), "Boot|extensions");
    Check("the keys", Join(settings.ListKeyNames("boot")), "dashboard_1|dashboard_2|launch");
    Check("has a section", settings.HasSection("EXTENSIONS") && !settings.HasSection("other") && settings.HasSection(""));
    Check("has a key", settings.HasKey("extensions", "Enabled") && !settings.HasKey("extensions", "launch"));

    ini::Document twice = ini::Document::ParseText("[a]\nk = 1\nother = x\nk = 2\n[A]\nk = 3\n");
    Check("a key that appears again is read in order", Join(twice.GetAllValues("a", "k")), "1|2|3");
    Check("the first line of a key is its value", twice.GetStringValue("a", "k", ""), "1");
    Check("a section that appears again is listed once", Join(twice.ListSectionNames()), "a");
    Check("keys listed twice", Join(twice.ListKeyNames("a")), "k|other|k|k");
}

void CheckIniTypedValues()
{
    ini::Document values = ini::Document::ParseText("[v]\na = yes\nb = No\nc = TRUE\nd = off\ne = 1\nf = 0\ng = maybe\n"
                                                    "i = 42\nj = -17\nk = 0x1F\nl = 0XfF\nm = -0x10\nn = 9223372036854775807\n"
                                                    "o = 9223372036854775808\np = -9223372036854775808\nq = 12abc\nr = \ns = +5\n");
    Check("yes", values.GetBoolValue("v", "a", false));
    Check("No", !values.GetBoolValue("v", "b", true));
    Check("TRUE", values.GetBoolValue("v", "c", false));
    Check("off", !values.GetBoolValue("v", "d", true));
    Check("1 and 0", values.GetBoolValue("v", "e", false) && !values.GetBoolValue("v", "f", true));
    Check("not a bool gives the fallback", values.GetBoolValue("v", "g", true) && !values.GetBoolValue("v", "g", false));
    Check("a decimal integer", values.GetIntegerValue("v", "i", 0) == 42);
    Check("a negative integer", values.GetIntegerValue("v", "j", 0) == -17);
    Check("hexadecimal", values.GetIntegerValue("v", "k", 0) == 31 && values.GetIntegerValue("v", "l", 0) == 255);
    Check("negative hexadecimal", values.GetIntegerValue("v", "m", 0) == -16);
    Check("the largest integer", values.GetIntegerValue("v", "n", 0) == INT64_MAX);
    Check("one past the largest gives the fallback", values.GetIntegerValue("v", "o", 7) == 7);
    Check("the smallest integer", values.GetIntegerValue("v", "p", 0) == INT64_MIN);
    Check("trailing letters give the fallback", values.GetIntegerValue("v", "q", 7) == 7);
    Check("an empty value gives the fallback", values.GetIntegerValue("v", "r", 7) == 7);
    Check("a plus sign", values.GetIntegerValue("v", "s", 0) == 5);
}

// --- INI: edits change only what they touch

void CheckIniSetValue()
{
    ini::Document settings = ini::Document::ParseText(OXOS_SETTINGS);
    Check("set in place", settings.SetValue("BOOT", "Dashboard_1", "E:\\new.xbe") == ini::Result::SUCCESS);
    std::string expected = OXOS_SETTINGS;
    expected.replace(expected.find("C:\\OXOS\\apps\\xodk_dash.xbe"), 26, "E:\\new.xbe");
    Check("only that value changed", settings.WriteText(), expected);

    ini::Document comment = ini::Document::ParseText("[gdb]\nenabled = no   ; the debugger\n");
    Check("set keeps the spaces and the comment", TextAfter(comment.SetBoolValue("gdb", "enabled", true), comment), "[gdb]\nenabled = yes   ; the debugger\n");
    Check("set empty keeps the comment", TextAfter(comment.SetValue("gdb", "enabled", ""), comment), "[gdb]\nenabled = ; the debugger\n");
    Check("set again after empty", TextAfter(comment.SetValue("gdb", "enabled", "no"), comment), "[gdb]\nenabled = no ; the debugger\n");
    ini::Document spelled = ini::Document::ParseText("  Static_IP=old\n");
    Check("set keeps the key's spelling and the missing spaces", TextAfter(spelled.SetValue("", "static_ip", "new"), spelled), "  Static_IP=new\n");
    ini::Document empty = ini::Document::ParseText("static_ip =\n");
    Check("set an empty key", TextAfter(empty.SetValue("", "static_ip", "192.0.2.10"), empty), "static_ip = 192.0.2.10\n");
    Check("set it empty again", TextAfter(empty.SetValue("", "static_ip", ""), empty), "static_ip =\n");
    ini::Document same = ini::Document::ParseText("a =   same  \n");
    Check("setting the same value changes nothing", TextAfter(same.SetValue("", "a", "same"), same), "a =   same  \n");

    ini::Document added = ini::Document::ParseText("[a]\nx = 1\n\n; about b\n[b]\ny = 2\n");
    Check("a new key goes after its section's last key", TextAfter(added.SetValue("a", "z", "3"), added), "[a]\nx = 1\nz = 3\n\n; about b\n[b]\ny = 2\n");
    Check("a new section goes at the end after a blank line", TextAfter(added.SetValue("c", "w", "4"), added),
          "[a]\nx = 1\nz = 3\n\n; about b\n[b]\ny = 2\n\n[c]\nw = 4\n");
    ini::Document windows = ini::Document::ParseText("[a]\r\nx = 1\r\n");
    Check("new lines take the file's endings", TextAfter(windows.SetValue("b", "y", "2"), windows), "[a]\r\nx = 1\r\n\r\n[b]\r\ny = 2\r\n");
    ini::Document unfinished = ini::Document::ParseText("[a]\nx = 1");
    Check("an unfinished last line is finished first", TextAfter(unfinished.SetValue("a", "y", "2"), unfinished), "[a]\nx = 1\ny = 2\n");
    ini::Document headerOnly = ini::Document::ParseText("[a]\n; nothing yet\n[b]\n");
    Check("a section without keys gets its first after its line", TextAfter(headerOnly.SetValue("a", "k", "v"), headerOnly),
          "[a]\nk = v\n; nothing yet\n[b]\n");
    ini::Document topless = ini::Document::ParseText("; header comment\n\n[a]\nx = 1\n");
    Check("a new top key goes before the first section's blank lines", TextAfter(topless.SetValue("", "version", "1"), topless),
          "; header comment\nversion = 1\n\n[a]\nx = 1\n");
    ini::Document fresh;
    Check("a new document: a top key", fresh.SetValue("", "a", "1") == ini::Result::SUCCESS);
    Check("a new document", TextAfter(fresh.SetValue("s", "b", "2"), fresh), "a = 1\n\n[s]\nb = 2\n");
    Check("an integer is written in decimal", fresh.SetIntegerValue("s", "n", -12) == ini::Result::SUCCESS && fresh.GetStringValue("s", "n", "") == "-12");
}

void CheckIniInvalid()
{
    ini::Document document = ini::Document::ParseText("[a]\nx = 1\n");
    std::string before = document.WriteText();
    Check("a value with a line break", document.SetValue("a", "x", "1\n[b]") == ini::Result::INVALID_VALUE);
    Check("a value with a comment in it", document.SetValue("a", "x", "1 ; 2") == ini::Result::INVALID_VALUE);
    Check("a value starting with ';'", document.SetValue("a", "x", ";1") == ini::Result::INVALID_VALUE);
    Check("a value with spaces around it", document.SetValue("a", "x", " 1") == ini::Result::INVALID_VALUE);
    Check("a key with '='", document.SetValue("a", "x=y", "1") == ini::Result::INVALID_NAME);
    Check("an empty key", document.SetValue("a", "", "1") == ini::Result::INVALID_NAME);
    Check("a key starting with '['", document.AddKey("a", "[x", "1") == ini::Result::INVALID_NAME);
    Check("a section with ']'", document.AddSection("a]b") == ini::Result::INVALID_NAME);
    Check("nothing changed", document.WriteText(), before);
    Check("a value with '=' and '>>' is fine", document.SetValue("a", "launch", "D:\\a.xbe >> E:\\b.xbe") == ini::Result::SUCCESS);
    Check("a ';' inside a word is fine", document.SetValue("a", "path", "a;b") == ini::Result::SUCCESS);
}

void CheckIniKeysAndSections()
{
    ini::Document document = ini::Document::ParseText("top = 1\n\n[a]\n; about x\nx = 1\nx = 2\ny = 3\n\n; about b\n[b]\nz = 4\n");
    Check("add a key that is there already", document.AddKey("a", "x", "5") == ini::Result::SUCCESS);
    Check("it is read after the others", Join(document.GetAllValues("a", "x")), "1|2|5");
    Check("remove every line of a key", document.RemoveKey("a", "X") && !document.HasKey("a", "x"));
    Check("removing a missing key", !document.RemoveKey("a", "x"));
    Check("the file after the keys' removal", document.WriteText(), "top = 1\n\n[a]\n; about x\ny = 3\n\n; about b\n[b]\nz = 4\n");
    Check("remove a section in the middle", document.RemoveSection("A"));
    Check("its comments go, the next one's stay", document.WriteText(), "top = 1\n\n; about b\n[b]\nz = 4\n");
    Check("remove the last section with its blank lines", TextAfter(document.RemoveSection("b"), document), "top = 1\n\n; about b\n");
    Check("removing a missing section", !document.RemoveSection("b"));
    Check("remove the top section's keys", document.RemoveSection("") && document.WriteText() == "\n; about b\n");
    Check("add a section", document.AddSection("new") == ini::Result::SUCCESS);
    Check("adding it again changes nothing", TextAfter(document.AddSection("NEW"), document), "\n; about b\n\n[new]\n");

    ini::Document replaced = ini::Document::ParseText("[s]\na = 1\n; keep me\nb = 2\n\n[t]\nc = 3\n");
    std::vector<ini::Setting> settings = {{"x", "10"}, {"y", "20"}};
    Check("replace a section's keys", replaced.ReplaceSectionKeys("s", settings) == ini::Result::SUCCESS);
    Check("the keys are where the first was, comments stay", replaced.WriteText(), "[s]\nx = 10\ny = 20\n; keep me\n\n[t]\nc = 3\n");
    Check("replace a missing section's keys", TextAfter(replaced.ReplaceSectionKeys("u", settings), replaced),
          "[s]\nx = 10\ny = 20\n; keep me\n\n[t]\nc = 3\n\n[u]\nx = 10\ny = 20\n");
    std::vector<ini::Setting> invalid = {{"ok", "1"}, {"bad=", "2"}};
    std::string before = replaced.WriteText();
    Check("an invalid setting changes nothing", replaced.ReplaceSectionKeys("s", invalid) == ini::Result::INVALID_NAME && replaced.WriteText() == before);
}

void CheckIniFiles(const std::filesystem::path &folder)
{
    std::string path = (folder / "settings.ini").string();
    ini::Document document;
    Check("a missing file", ini::Document::LoadFile(path.c_str(), &document) == ini::Result::FILE_NOT_FOUND);
    document = ini::Document::ParseText(OXOS_SETTINGS);
    Check("save", document.SaveFile(path.c_str()) == ini::Result::SUCCESS);
    Check("the file holds the text", ReadWhole(path), OXOS_SETTINGS);
    Check("no temporary file is left", !std::filesystem::exists(safe_save::MakeTemporaryPath(path)));
    Check("save over it", document.SetValue("Boot", "launch", "x") == ini::Result::SUCCESS && document.SaveFile(path.c_str()) == ini::Result::SUCCESS);
    ini::Document loaded;
    Check("load", ini::Document::LoadFile(path.c_str(), &loaded) == ini::Result::SUCCESS);
    Check("it loads what was saved", loaded.WriteText(), document.WriteText());
    std::string longName = (folder / std::string(safe_save::GetLongestNameCharacters(folder.string().c_str()) + 1, 'n')).string();
    Check("a name longer than FATX allows", document.SaveFile(longName.c_str()) == ini::Result::INVALID_NAME);
    std::string noFolder = (folder / "missing" / "settings.ini").string();
    Check("a folder that is not there", document.SaveFile(noFolder.c_str()) == ini::Result::WRITE_FAILED);
}

// --- JSON

json::Document Parse(const std::string &text, json::ParseOptions options = {})
{
    json::Document document;
    json::ParseError error;
    if (json::Document::ParseText(text, options, &document, &error) != json::Result::SUCCESS)
        std::printf("files_host: (parse failed at %zu:%zu, %s)\n", error.line, error.column, error.reason.c_str());
    return document;
}

std::string Write(const json::Document &document, json::Formatting formatting = json::Formatting::COMPACT)
{
    std::string text;
    json::Result result = document.WriteText(formatting, &text);
    return result == json::Result::SUCCESS ? text : std::string("error: ") + json::DescribeResult(result);
}

// The document's compact text after an edit, or the edit's failure.
std::string WriteAfter(json::Result result, const json::Document &document)
{
    return result == json::Result::SUCCESS ? Write(document) : std::string("error: ") + json::DescribeResult(result);
}

const std::string TITLE = R"({"name":"Sample","video":{"width":640,"height":480,"modes":["480p","720p"]},"volume":0.75,)"
                          R"("muted":false,"saves":null,"big":18446744073709551615,"small":-9223372036854775808})";

void CheckJsonReading()
{
    json::Document document = Parse(TITLE);
    json::Value root = document.GetRoot();
    Check("compact text reads back the same", Write(document), TITLE);
    Check("an object", root.GetType() == json::ValueType::OBJECT && root.CountItems() == 7);
    Check("a string", root.GetMember("name").GetStringValue(""), "Sample");
    Check("an integer", root.GetMember("video").GetMember("width").GetIntegerValue(0) == 640);
    Check("a pointer", root.FindByPointer("/video/modes/1").GetStringValue(""), "720p");
    Check("an empty pointer is the value itself", root.FindByPointer("").GetType() == json::ValueType::OBJECT);
    Check("an element", root.GetMember("video").GetMember("modes").GetElement(0).GetStringValue(""), "480p");
    Check("a real", root.GetMember("volume").GetRealValue(0) == 0.75);
    Check("an integer read as a real", root.FindByPointer("/video/height").GetRealValue(0) == 480.0);
    Check("a real is not an integer", root.GetMember("volume").GetIntegerValue(7) == 7);
    Check("a bool", !root.GetMember("muted").GetBoolValue(true));
    Check("null", root.GetMember("saves").GetType() == json::ValueType::NULL_VALUE);
    Check("the largest unsigned integer", root.GetMember("big").GetUnsignedValue(0) == UINT64_MAX);
    Check("too big for int64_t gives the fallback", root.GetMember("big").GetIntegerValue(7) == 7);
    Check("the smallest integer", root.GetMember("small").GetIntegerValue(0) == INT64_MIN);
    Check("negative is not unsigned", root.GetMember("small").GetUnsignedValue(7) == 7);
    Check("member names in order", Join(root.ListMemberNames()), "name|video|volume|muted|saves|big|small");
    Check("a member by index", root.GetMemberNameAt(2) == "volume" && root.GetMemberValueAt(2).GetRealValue(0) == 0.75);
    Check("past the last member", root.GetMemberNameAt(99).empty() && root.GetMemberValueAt(99).GetType() == json::ValueType::MISSING);
    json::Value missing = root.GetMember("nothing").GetMember("deeper").GetElement(3);
    Check("missing values chain", missing.GetType() == json::ValueType::MISSING && missing.GetIntegerValue(5) == 5);
    Check("a missing value counts nothing", missing.CountItems() == 0 && missing.ListMemberNames().empty());
    Check("a string is not a number", root.GetMember("name").GetIntegerValue(3) == 3);

    json::Document text = Parse(R"(["a\u0000b","caf\u00e9","\ud83d\ude00"])");
    Check("a string may hold NUL", text.GetRoot().GetElement(0).GetStringValue("") == std::string("a\0b", 3));
    Check("escapes become UTF-8", text.GetRoot().GetElement(1).GetStringValue(""), "caf\xC3\xA9");
    Check("surrogate pairs", text.GetRoot().GetElement(2).GetStringValue(""), "\xF0\x9F\x98\x80");
    json::Document twice = Parse(R"({"a":1,"a":2})");
    Check("a name that appears twice gives the first", twice.GetRoot().GetMember("a").GetIntegerValue(0) == 1);
    Check("a byte order mark is skipped", Parse("\xEF\xBB\xBF{\"a\":1}").GetRoot().GetMember("a").GetIntegerValue(0) == 1);
}

void CheckJsonErrors()
{
    json::Document document;
    json::ParseError error;
    Check("not JSON", json::Document::ParseText("{\n  \"a\": 1,\n  \"b\": x\n}", {}, &document, &error) == json::Result::INVALID_JSON);
    Check("the error's line and column", std::to_string(error.line) + ":" + std::to_string(error.column), "3:8");
    Check("the error has a reason", !error.reason.empty());
    Check("a failed parse leaves an empty document", document.GetRoot().GetType() == json::ValueType::MISSING);
    Check("empty text", json::Document::ParseText("", {}, &document, nullptr) == json::Result::INVALID_JSON);
    Check("invalid UTF-8", json::Document::ParseText("[\"\xC3\x28\"]", {}, &document, nullptr) == json::Result::INVALID_JSON);
    Check("text after the value", json::Document::ParseText("{} {}", {}, &document, nullptr) == json::Result::INVALID_JSON);

    const std::string handEdited = "{\n  // the width\n  \"width\": 640, /* old: 320 */\n  \"modes\": [1, 2,],\n}\n";
    Check("comments are refused by default", json::Document::ParseText(handEdited, {}, &document, nullptr) == json::Result::INVALID_JSON);
    json::ParseOptions comments{true, false};
    Check("trailing commas are refused without their option",
          json::Document::ParseText(handEdited, comments, &document, nullptr) == json::Result::INVALID_JSON);
    json::ParseOptions both{true, true};
    Check("both options take a hand-edited file", json::Document::ParseText(handEdited, both, &document, nullptr) == json::Result::SUCCESS);
    Check("and read it", document.GetRoot().FindByPointer("/modes/1").GetIntegerValue(0) == 2);

    std::string deep(300, '[');
    deep += std::string(300, ']');
    Check("deep nesting", json::Document::ParseText(deep, {}, &document, nullptr) == json::Result::SUCCESS);
}

void CheckJsonChanging()
{
    json::Document document = Parse(R"({"a":1,"b":2,"a":3})");
    json::Value root = document.GetRoot();
    Check("set replaces every member of the name in the first's place", WriteAfter(root.SetStringMember("a", "x"), document), R"({"a":"x","b":2})");
    Check("a new member goes at the end", WriteAfter(root.SetBoolMember("c", true), document), R"({"a":"x","b":2,"c":true})");
    Check("the smallest integer", root.SetIntegerMember("d", INT64_MIN) == json::Result::SUCCESS);
    Check("integers", WriteAfter(root.SetUnsignedMember("e", UINT64_MAX), document),
          R"({"a":"x","b":2,"c":true,"d":-9223372036854775808,"e":18446744073709551615})");
    Check("remove a member", root.RemoveMember("d") && root.RemoveMember("e") && !root.RemoveMember("e"));
    Check("a real", root.SetRealMember("f", 0.1) == json::Result::SUCCESS);
    Check("null", WriteAfter(root.SetNullMember("g"), document), R"({"a":"x","b":2,"c":true,"f":0.1,"g":null})");
    Check("not a number", root.SetRealMember("h", std::nan("")) == json::Result::INVALID_VALUE);
    Check("infinite", root.SetRealMember("h", INFINITY) == json::Result::INVALID_VALUE);
    json::Value list = root.SetArrayMember("list");
    Check("append to an array", list.AppendString("s") == json::Result::SUCCESS && list.AppendInteger(-1) == json::Result::SUCCESS &&
                                    list.AppendUnsigned(2) == json::Result::SUCCESS && list.AppendReal(1.5) == json::Result::SUCCESS &&
                                    list.AppendBool(false) == json::Result::SUCCESS && list.AppendNull() == json::Result::SUCCESS);
    json::Value inner = list.AppendObject();
    Check("an object in an array", inner.SetStringMember("k", "v") == json::Result::SUCCESS && list.AppendArray().AppendInteger(9) == json::Result::SUCCESS);
    Check("remove an element", list.RemoveElement(1) && !list.RemoveElement(99));
    Check("the whole", Write(document), R"({"a":"x","b":2,"c":true,"f":0.1,"g":null,"list":["s",2,1.5,false,null,{"k":"v"},[9]]})");
    json::Value child = root.SetObjectMember("child");
    Check("a new object member", child.GetType() == json::ValueType::OBJECT && child.SetIntegerMember("n", 1) == json::Result::SUCCESS);
    Check("it is in the tree", root.FindByPointer("/child/n").GetIntegerValue(0) == 1);
    Check("a member on an array", list.SetIntegerMember("x", 1) == json::Result::WRONG_TYPE);
    Check("an element on an object", root.AppendInteger(1) == json::Result::WRONG_TYPE);
    Check("a member on a missing value", root.GetMember("none").SetIntegerMember("x", 1) == json::Result::WRONG_TYPE);
    Check("an object member on a missing value", root.GetMember("none").SetObjectMember("x").GetType() == json::ValueType::MISSING);
    Check("names and strings are copied", [&] {
        std::string name = "temporary";
        std::string value = "text";
        bool set = root.SetStringMember(name, value) == json::Result::SUCCESS;
        name.assign("overwritten");
        value.assign("overwritten");
        return set && root.GetMember("temporary").GetStringValue("") == "text";
    }());
    Check("a string that is not UTF-8 cannot be written", root.SetStringMember("bad", "\xFF") == json::Result::SUCCESS &&
                                                              Write(document).starts_with("error"));
    Check("remove it again", root.RemoveMember("bad") && !Write(document).starts_with("error"));

    json::Document created = json::Document::CreateObjectDocument();
    Check("a new object document", Write(created), "{}");
    Check("a new array document", Write(json::Document::CreateArrayDocument()), "[]");
    Check("an empty document", Write(json::Document()), "");
    Check("indented text: members", created.GetRoot().SetIntegerMember("a", 1) == json::Result::SUCCESS &&
                                         created.GetRoot().SetArrayMember("b").AppendInteger(2) == json::Result::SUCCESS);
    Check("indented text", Write(created, json::Formatting::INDENTED), "{\n    \"a\": 1,\n    \"b\": [\n        2\n    ]\n}\n");
    json::Document moved = std::move(created);
    Check("a moved document keeps its values", moved.GetRoot().GetMember("a").GetIntegerValue(0) == 1);
}

void CheckJsonFiles(const std::filesystem::path &folder)
{
    std::string path = (folder / "settings.json").string();
    json::Document document;
    json::ParseError error;
    Check("a missing file", json::Document::LoadFile(path.c_str(), {}, &document, &error) == json::Result::FILE_NOT_FOUND);
    document = Parse(TITLE);
    Check("save", document.SaveFile(path.c_str(), json::Formatting::INDENTED) == json::Result::SUCCESS);
    Check("no temporary file is left", !std::filesystem::exists(safe_save::MakeTemporaryPath(path)));
    json::Document loaded;
    Check("load", json::Document::LoadFile(path.c_str(), {}, &loaded, &error) == json::Result::SUCCESS);
    Check("it loads what was saved", Write(loaded), TITLE);
    std::ofstream(path, std::ios::binary) << "{ broken";
    Check("a broken file", json::Document::LoadFile(path.c_str(), {}, &loaded, &error) == json::Result::INVALID_JSON && error.line == 1);
    std::string longName = (folder / std::string(safe_save::GetLongestNameCharacters(folder.string().c_str()) + 1, 'n')).string();
    Check("a name longer than FATX allows", document.SaveFile(longName.c_str(), json::Formatting::COMPACT) == json::Result::INVALID_NAME);
}

// --- Safe saves

void CheckSafeSave(const std::filesystem::path &folder)
{
    std::string path = (folder / "data.bin").string();
    std::vector<std::byte> bytes;
    for (int value = 0; value < 70000; value++)
        bytes.push_back(static_cast<std::byte>(value * 7));
    Check("save bytes", safe_save::ReplaceFileContents(path.c_str(), bytes) == safe_save::Result::SUCCESS);
    std::vector<std::byte> read;
    Check("read them back", safe_save::ReadFileContents(path.c_str(), &read) == safe_save::Result::SUCCESS && read == bytes);
    Check("no temporary file is left", !std::filesystem::exists(safe_save::MakeTemporaryPath(path)));
    std::ofstream(safe_save::MakeTemporaryPath(path), std::ios::binary) << "left by a power cut";
    Check("replace with text over a left-over temporary file",
          safe_save::ReplaceFileContents(path.c_str(), std::string_view("short")) == safe_save::Result::SUCCESS);
    std::string text;
    Check("the text replaced the bytes", safe_save::ReadFileContents(path.c_str(), &text) == safe_save::Result::SUCCESS && text == "short");
    Check("an empty file", safe_save::ReplaceFileContents(path.c_str(), std::string_view()) == safe_save::Result::SUCCESS &&
                               safe_save::ReadFileContents(path.c_str(), &text) == safe_save::Result::SUCCESS && text.empty());
    Check("a missing file", safe_save::ReadFileContents((folder / "none.bin").string().c_str(), &text) == safe_save::Result::FILE_NOT_FOUND);
    // The build machine's drive takes longer names than FATX (255 on Linux); the console's FATX drives take 42.
    size_t longest = safe_save::GetLongestNameCharacters(folder.string().c_str());
    Check("the drive's longest name", longest >= safe_save::FATX_NAME_CHARACTERS &&
                                          safe_save::GetLongestNameCharacters((folder / "not" / "there.bin").string().c_str()) == longest);
    std::string fits = (folder / std::string(longest, 'a')).string();
    Check("a name of the drive's longest", safe_save::ReplaceFileContents(fits.c_str(), std::string_view("x")) == safe_save::Result::SUCCESS);
    std::string profileTemporary = safe_save::MakeTemporaryPath("E:\\UDATA\\584f0001\\profile.bin");
    Check("the temporary name", profileTemporary.starts_with("E:\\UDATA\\584f0001\\xodk_") && profileTemporary.ends_with(".tmp") &&
                                    profileTemporary.size() == std::string_view("E:\\UDATA\\584f0001\\").size() + 17 &&
                                    safe_save::MakeTemporaryPath("a/b/profile.bin") == "a/b/" + safe_save::MakeTemporaryPath("profile.bin") &&
                                    safe_save::MakeTemporaryPath("profile.bin") != safe_save::MakeTemporaryPath("profile.ini"));
    Check("a name one too long", safe_save::ReplaceFileContents((fits + "b").c_str(), std::string_view("x")) == safe_save::Result::NAME_TOO_LONG);
    Check("a folder that is not there", safe_save::ReplaceFileContents((folder / "missing" / "a.bin").string().c_str(), std::string_view("x")) ==
                                            safe_save::Result::WRITE_FAILED);

    void *data = nullptr;
    size_t size = 0;
    Check("C: replace", xodk_safe_save_replace_file_contents(path.c_str(), "c data", 6) == XODK_SAFE_SAVE_SUCCESS);
    Check("C: read", xodk_safe_save_read_file_contents(path.c_str(), &data, &size) == XODK_SAFE_SAVE_SUCCESS && size == 6 &&
                         std::string(static_cast<const char *>(data), size) == "c data");
    std::free(data);
    Check("C: a missing file", xodk_safe_save_read_file_contents((folder / "none.bin").string().c_str(), &data, &size) == XODK_SAFE_SAVE_FILE_NOT_FOUND &&
                                   data == nullptr && size == 0);
}

// --- Zip archives

// Runs python3 with a short program and its arguments; what it printed, or "error".
std::string RunPython(const std::string &program, const std::vector<std::string> &arguments)
{
    std::string command = "python3 -I -c '" + program + "'";
    for (const std::string &argument : arguments)
        command += " '" + argument + "'";
    std::FILE *pipe = popen(command.c_str(), "r");
    if (pipe == nullptr)
        return "error";
    std::string output;
    char buffer[512];
    size_t count = 0;
    while ((count = std::fread(buffer, 1, sizeof(buffer), pipe)) > 0)
        output.append(buffer, count);
    return pclose(pipe) == 0 ? output : "error: " + output;
}

void WriteWhole(const std::filesystem::path &path, const std::string &contents)
{
    std::filesystem::create_directories(path.parent_path());
    std::ofstream(path, std::ios::binary) << contents;
}

// A folder tree to archive: nested folders, an empty one, a text file and 300 KB of bytes that do not compress.
std::filesystem::path MakeTree(const std::filesystem::path &folder)
{
    std::filesystem::path tree = folder / "tree";
    WriteWhole(tree / "readme.txt", "hello zip\n");
    WriteWhole(tree / "apps" / "app.xbe", std::string(5000, 'x'));
    std::string noise;
    uint32_t state = 12345;
    for (int index = 0; index < 300000; index++) {
        state = state * 1103515245u + 12345u;
        noise.push_back(static_cast<char>(state >> 24));
    }
    WriteWhole(tree / "apps" / "data" / "noise.bin", noise);
    std::filesystem::create_directories(tree / "empty");
    return tree;
}

bool SameTree(const std::filesystem::path &first, const std::filesystem::path &second)
{
    std::vector<std::string> names;
    for (const auto &entry : std::filesystem::recursive_directory_iterator(first)) {
        std::filesystem::path relative = std::filesystem::relative(entry.path(), first);
        std::filesystem::path other = second / relative;
        if (entry.is_directory() ? !std::filesystem::is_directory(other) : ReadWhole(entry.path()) != ReadWhole(other))
            return false;
        names.push_back(relative.string());
    }
    size_t count = 0;
    for ([[maybe_unused]] const auto &entry : std::filesystem::recursive_directory_iterator(second))
        count++;
    return count == names.size();
}

void CheckZipWriteAndRead(const std::filesystem::path &folder)
{
    std::filesystem::path tree = MakeTree(folder);
    std::string archive = (folder / "tree.zip").string();
    zip::Writer writer;
    Check("zip: create", zip::Writer::CreateFile(archive.c_str(), &writer) == zip::Result::SUCCESS);
    Check("zip: add a folder", writer.AddFolder(tree.string().c_str(), "tree") == zip::Result::SUCCESS);
    std::string note = "added from memory";
    Check("zip: add bytes", writer.AddBytes("notes\\note.txt", std::as_bytes(std::span(note))) == zip::Result::SUCCESS);
    Check("zip: add an empty folder", writer.AddEmptyFolder("logs") == zip::Result::SUCCESS);
    Check("zip: a path leaving the archive", writer.AddBytes("../evil.txt", std::as_bytes(std::span(note))) == zip::Result::INVALID_PATH);
    Check("zip: no archive before Finish", !std::filesystem::exists(archive) && std::filesystem::exists(safe_save::MakeTemporaryPath(archive)));
    Check("zip: finish", writer.Finish() == zip::Result::SUCCESS);
    Check("zip: no temporary file is left", std::filesystem::exists(archive) && !std::filesystem::exists(safe_save::MakeTemporaryPath(archive)));

    std::string listed = RunPython("import sys, zipfile\nz = zipfile.ZipFile(sys.argv[1])\nassert z.testzip() is None\n"
                                   "print(\" \".join(sorted(z.namelist())), z.getinfo(\"tree/apps/data/noise.bin\").file_size)",
                                   {archive});
    Check("zip: Python reads the archive", listed,
          "logs/ notes/note.txt tree/ tree/apps/ tree/apps/app.xbe tree/apps/data/ tree/apps/data/noise.bin tree/empty/ tree/readme.txt 300000\n");

    zip::Reader reader;
    Check("zip: open", zip::Reader::OpenFile(archive.c_str(), &reader) == zip::Result::SUCCESS);
    Check("zip: the entries", reader.ListEntries().size() == 9);
    zip::ExtractReport report;
    Check("zip: check every entry", reader.CheckEntries(&report) == zip::Result::SUCCESS && report.problemPaths.empty());
    std::filesystem::path out = folder / "out";
    Check("zip: extract everything", reader.ExtractAll(out.string().c_str(), &report) == zip::Result::SUCCESS);
    Check("zip: files written", report.filesWritten == 4);
    Check("zip: the tree comes back the same", SameTree(tree, out / "tree"));
    Check("zip: the empty folders come back", std::filesystem::is_directory(out / "logs") && std::filesystem::is_directory(out / "tree" / "empty"));
    Check("zip: bytes from memory", ReadWhole(out / "notes" / "note.txt"), note);
    std::string streamed;
    Check("zip: read an entry in pieces", reader.ReadEntryInChunks("tree/apps/data/noise.bin", [&](std::span<const std::byte> data) {
        streamed.append(reinterpret_cast<const char *>(data.data()), data.size());
        return true;
    }) == zip::Result::SUCCESS);
    Check("zip: the pieces are the file", streamed == ReadWhole(tree / "apps" / "data" / "noise.bin"));
    Check("zip: stop reading", reader.ReadEntryInChunks("tree/apps/data/noise.bin", [](std::span<const std::byte>) {
        return false;
    }) == zip::Result::STOPPED);
    Check("zip: a missing entry", reader.ExtractEntry("nothing.txt", (folder / "x").string().c_str()) == zip::Result::ENTRY_NOT_FOUND);
    std::string single = (folder / "single.txt").string();
    Check("zip: extract one entry", reader.ExtractEntry("tree/readme.txt", single.c_str()) == zip::Result::SUCCESS &&
                                        ReadWhole(single) == "hello zip\n");

    zip::Writer abandoned;
    std::string kept = (folder / "kept.zip").string();
    std::filesystem::copy_file(archive, kept);
    Check("zip: start an archive over an old one", zip::Writer::CreateFile(kept.c_str(), &abandoned) == zip::Result::SUCCESS &&
                                                       abandoned.AddBytes("a.txt", std::as_bytes(std::span(note))) == zip::Result::SUCCESS);
    abandoned = zip::Writer();
    Check("zip: an unfinished archive leaves the old one",
          ReadWhole(kept) == ReadWhole(archive) && !std::filesystem::exists(safe_save::MakeTemporaryPath(kept)));
}

void CheckZipFromPython(const std::filesystem::path &folder)
{
    std::string archive = (folder / "python.zip").string();
    std::string made = RunPython("import sys, zipfile\nz = zipfile.ZipFile(sys.argv[1], \"w\")\n"
                                 "z.writestr(\"stored.txt\", \"stored data\", compress_type=zipfile.ZIP_STORED)\n"
                                 "z.writestr(\"dir/deflated.txt\", \"deflated \" * 1000, compress_type=zipfile.ZIP_DEFLATED)\n"
                                 "z.writestr(\"bzip2.txt\", \"bzip2\", compress_type=zipfile.ZIP_BZIP2)\nz.close()\nprint(\"made\")",
                                 {archive});
    if (made != "made\n") {
        std::printf("files_host: SKIP zip archives from Python (%s)\n", made.c_str());
        return;
    }
    zip::Reader reader;
    Check("zip: open Python's archive", zip::Reader::OpenFile(archive.c_str(), &reader) == zip::Result::SUCCESS);
    std::string stored = (folder / "stored.txt").string();
    Check("zip: a stored entry", reader.ExtractEntry("stored.txt", stored.c_str()) == zip::Result::SUCCESS && ReadWhole(stored) == "stored data");
    std::string deflated = (folder / "deflated.txt").string();
    std::string expected;
    for (int index = 0; index < 1000; index++)
        expected += "deflated ";
    Check("zip: a deflated entry", reader.ExtractEntry("dir/deflated.txt", deflated.c_str()) == zip::Result::SUCCESS && ReadWhole(deflated) == expected);
    std::string other = (folder / "bzip2.txt").string();
    Check("zip: another method is refused", reader.ExtractEntry("bzip2.txt", other.c_str()) == zip::Result::UNSUPPORTED_METHOD &&
                                                 !std::filesystem::exists(other));
    zip::ExtractReport report;
    Check("zip: the check names it", reader.CheckEntries(&report) == zip::Result::UNSUPPORTED_METHOD && Join(report.problemPaths) == "bzip2.txt");

    std::string corrupt = (folder / "corrupt.zip").string();
    RunPython("import sys, zipfile\nz = zipfile.ZipFile(sys.argv[1], \"w\")\n"
              "z.writestr(\"good.txt\", \"good\", compress_type=zipfile.ZIP_STORED)\n"
              "z.writestr(\"bad.txt\", \"ABCDEFGHIJ\", compress_type=zipfile.ZIP_STORED)\nz.close()\n"
              "data = bytearray(open(sys.argv[1], \"rb\").read())\ndata[data.index(b\"ABCDEFGHIJ\")] = ord(\"Z\")\n"
              "open(sys.argv[1], \"wb\").write(data)",
              {corrupt});
    zip::Reader damaged;
    Check("zip: open a damaged archive", zip::Reader::OpenFile(corrupt.c_str(), &damaged) == zip::Result::SUCCESS);
    Check("zip: the check finds the bad checksum", damaged.CheckEntries(&report) == zip::Result::CHECKSUM_MISMATCH &&
                                                       Join(report.problemPaths) == "bad.txt");
    std::string target = (folder / "bad.txt").string();
    WriteWhole(target, "old contents");
    Check("zip: a bad checksum does not replace the file", damaged.ExtractEntry("bad.txt", target.c_str()) == zip::Result::CHECKSUM_MISMATCH &&
                                                               ReadWhole(target) == "old contents" &&
                                                               !std::filesystem::exists(safe_save::MakeTemporaryPath(target)));

    std::string unsafe = (folder / "unsafe.zip").string();
    std::string longFile(safe_save::GetLongestNameCharacters(folder.string().c_str()) + 1, 'f');
    std::string longFolder(safe_save::GetLongestNameCharacters(folder.string().c_str()) + 1, 'd');
    RunPython("import sys, zipfile\nz = zipfile.ZipFile(sys.argv[1], \"w\")\nz.writestr(\"fine.txt\", \"x\")\n"
              "z.writestr(\"../evil.txt\", \"x\")\nz.writestr(sys.argv[2], \"x\")\nz.writestr(sys.argv[3] + \"/a.txt\", \"x\")\n"
              "z.writestr(\"bad:name.txt\", \"x\")\nz.close()",
              {unsafe, longFile, longFolder});
    zip::Reader risky;
    std::filesystem::path out = folder / "unsafe_out";
    Check("zip: open an archive with bad paths", zip::Reader::OpenFile(unsafe.c_str(), &risky) == zip::Result::SUCCESS);
    Check("zip: bad paths stop the extraction", risky.ExtractAll(out.string().c_str(), &report) == zip::Result::INVALID_PATH);
    Check("zip: every bad path is listed", Join(report.problemPaths), "../evil.txt|" + longFile + "|" + longFolder + "/a.txt|bad:name.txt");
    Check("zip: nothing was written", !std::filesystem::exists(out) && !std::filesystem::exists(folder / "evil.txt"));

    // Names of FATX's whole 42 characters, as OXOS's release archives hold, extract: the temporary file has a short name.
    std::string fullNames = (folder / "full_names.zip").string();
    std::string fullName = "X-Men Legends II - Rise of A (NTSC p9).etm";
    RunPython("import sys, zipfile\nz = zipfile.ZipFile(sys.argv[1], \"w\")\nz.writestr(\"OXOS/trainers/\" + sys.argv[2], \"trainer\")\nz.close()",
              {fullNames, fullName});
    zip::Reader full;
    std::filesystem::path fullOut = folder / "full_names_out";
    Check("zip: a 42-character name extracts", fullName.size() == safe_save::FATX_NAME_CHARACTERS &&
                                                   zip::Reader::OpenFile(fullNames.c_str(), &full) == zip::Result::SUCCESS &&
                                                   full.ExtractAll(fullOut.string().c_str(), &report) == zip::Result::SUCCESS &&
                                                   ReadWhole((fullOut / "OXOS" / "trainers" / fullName).string()) == "trainer");
    // A name FATX refuses is refused by a check for FATX and taken by one for this drive.
    std::string beyondFATX = (folder / "beyond_fatx.zip").string();
    std::string beyondName(safe_save::FATX_NAME_CHARACTERS + 1, 'x');
    RunPython("import sys, zipfile\nz = zipfile.ZipFile(sys.argv[1], \"w\")\nz.writestr(sys.argv[2], \"long\")\nz.close()", {beyondFATX, beyondName});
    zip::Reader beyond;
    Check("zip: a 43-character name fails the check for FATX", zip::Reader::OpenFile(beyondFATX.c_str(), &beyond) == zip::Result::SUCCESS &&
                                                                    beyond.CheckEntries(&report) == zip::Result::NAME_TOO_LONG);
    Check("zip: and passes the check for a drive that takes it", beyond.CheckEntries(&report, folder.string().c_str()) == zip::Result::SUCCESS);

    std::string notZip = (folder / "not.zip").string();
    WriteWhole(notZip, "this is not a zip archive at all");
    Check("zip: not an archive", zip::Reader::OpenFile(notZip.c_str(), &reader) == zip::Result::INVALID_ARCHIVE);
    Check("zip: a missing archive", zip::Reader::OpenFile((folder / "none.zip").string().c_str(), &reader) == zip::Result::FILE_NOT_FOUND);
}

// Records a call sequence of progress reports: whether they only went forward, and the last one.
struct ProgressLog {
    zip::Progress last;
    size_t calls = 0;
    bool forward = true;
    size_t stopAfterCalls = SIZE_MAX;

    zip::ProgressFunction Function()
    {
        return [this](const zip::Progress &progress) {
            forward = forward && progress.bytesDone >= last.bytesDone && progress.filesDone >= last.filesDone &&
                      progress.bytesDone <= progress.bytesTotal && progress.filesDone <= progress.filesTotal;
            last = progress;
            last.currentPath = {};
            calls++;
            return calls < stopAfterCalls;
        };
    }

    // Whether the work ended whole: every file and byte counted.
    [[nodiscard]] bool EndedWhole(size_t files, uint64_t bytes) const
    {
        return forward && calls > files && last.filesDone == files && last.filesTotal == files && last.bytesDone == bytes && last.bytesTotal == bytes;
    }
};

void CheckZipCompressionAndProgress(const std::filesystem::path &folder)
{
    std::filesystem::path tree = MakeTree(folder / "progress");
    constexpr size_t TREE_FILES = 3;
    constexpr uint64_t TREE_BYTES = 10 + 5000 + 300000;
    const std::pair<zip::Compression, const char *> compressions[] = {
        {zip::Compression::STORE, "STORE"}, {zip::Compression::FAST, "FAST"}, {zip::Compression::DEFAULT, "DEFAULT"}, {zip::Compression::BEST, "BEST"}};
    for (const auto &[compression, name] : compressions) {
        std::string archive = (folder / (std::string("compression_") + name + ".zip")).string();
        zip::Writer writer;
        ProgressLog log;
        bool created = zip::Writer::CreateFile(archive.c_str(), &writer) == zip::Result::SUCCESS;
        writer.SetCompression(compression);
        bool written = created && writer.AddFolder(tree.string().c_str(), "tree", log.Function()) == zip::Result::SUCCESS &&
                       writer.Finish() == zip::Result::SUCCESS;
        Check(std::string("zip: AddFolder with ") + name + " and progress", written && log.EndedWhole(TREE_FILES, TREE_BYTES));
        std::string method = RunPython("import sys, zipfile\nz = zipfile.ZipFile(sys.argv[1])\nassert z.testzip() is None\n"
                                       "print(z.getinfo(\"tree/apps/app.xbe\").compress_type)",
                                       {archive});
        Check(std::string("zip: Python reads ") + name, method, compression == zip::Compression::STORE ? "0\n" : "8\n");
        zip::Reader reader;
        zip::ExtractReport report;
        std::filesystem::path out = folder / (std::string("compression_out_") + name);
        Check(std::string("zip: ") + name + " extracts the same tree", zip::Reader::OpenFile(archive.c_str(), &reader) == zip::Result::SUCCESS &&
                                                                         reader.ExtractAll(out.string().c_str(), &report) == zip::Result::SUCCESS &&
                                                                         SameTree(tree, out / "tree"));
    }

    std::string archive = (folder / "compression_FAST.zip").string();
    zip::Reader reader;
    zip::ExtractReport report;
    Check("zip: open for progress", zip::Reader::OpenFile(archive.c_str(), &reader) == zip::Result::SUCCESS);
    ProgressLog checking;
    Check("zip: CheckEntries with progress", reader.CheckEntries(&report, nullptr, checking.Function()) == zip::Result::SUCCESS &&
                                                 checking.EndedWhole(TREE_FILES, TREE_BYTES));
    ProgressLog extracting;
    Check("zip: ExtractAll with progress", reader.ExtractAll((folder / "progress_out").string().c_str(), &report, extracting.Function()) ==
                                                   zip::Result::SUCCESS &&
                                               extracting.EndedWhole(TREE_FILES, TREE_BYTES));
    ProgressLog stopCheck;
    stopCheck.stopAfterCalls = 1;
    Check("zip: CheckEntries stops", reader.CheckEntries(&report, nullptr, stopCheck.Function()) == zip::Result::STOPPED && stopCheck.calls == 1 &&
                                         report.problemPaths.empty());
    ProgressLog stopExtract;
    stopExtract.stopAfterCalls = 1;
    Check("zip: ExtractAll stops", reader.ExtractAll((folder / "stopped_out").string().c_str(), &report, stopExtract.Function()) == zip::Result::STOPPED &&
                                       stopExtract.calls == 1);

    std::string stoppedArchive = (folder / "stopped.zip").string();
    WriteWhole(stoppedArchive, "the old archive");
    zip::Writer writer;
    ProgressLog stopWrite;
    stopWrite.stopAfterCalls = 2;
    Check("zip: AddFolder stops", zip::Writer::CreateFile(stoppedArchive.c_str(), &writer) == zip::Result::SUCCESS &&
                                      writer.AddFolder(tree.string().c_str(), "tree", stopWrite.Function()) == zip::Result::STOPPED && stopWrite.calls == 2);
    Check("zip: a stopped writer is abandoned", writer.Finish() == zip::Result::WRITE_FAILED && ReadWhole(stoppedArchive) == "the old archive" &&
                                                    !std::filesystem::exists(safe_save::MakeTemporaryPath(stoppedArchive)));
}

// Counts a C progress function's calls; the context is a size_t.
bool CountProgress(const xodk_zip_progress *progress, void *context)
{
    *static_cast<size_t *>(context) += progress->current_path != nullptr ? 1 : 0;
    return true;
}

bool CollectChunk(const void *, size_t size, void *context)
{
    *static_cast<size_t *>(context) += size;
    return true;
}

void CheckZipCApi(const std::filesystem::path &folder)
{
    std::string archive = (folder / "c.zip").string();
    xodk_zip_writer *writer = nullptr;
    Check("zip C: create", xodk_zip_create_file(archive.c_str(), &writer) == XODK_ZIP_SUCCESS);
    Check("zip C: add bytes", xodk_zip_add_bytes(writer, "a/b.txt", "c data", 6) == XODK_ZIP_SUCCESS);
    Check("zip C: finish", xodk_zip_finish(writer) == XODK_ZIP_SUCCESS);
    xodk_zip_free_writer(writer);
    xodk_zip_reader *reader = nullptr;
    Check("zip C: open", xodk_zip_open_file(archive.c_str(), &reader) == XODK_ZIP_SUCCESS && xodk_zip_count_entries(reader) == 1);
    char path[64];
    xodk_zip_entry entry{};
    Check("zip C: an entry", xodk_zip_get_entry_path(reader, 0, path, sizeof(path)) == 7 && std::string(path) == "a/b.txt" &&
                                 xodk_zip_get_entry(reader, 0, &entry) && entry.size == 6 && !entry.is_folder);
    size_t total = 0;
    Check("zip C: read in pieces", xodk_zip_read_entry_in_chunks(reader, "a/b.txt", CollectChunk, &total) == XODK_ZIP_SUCCESS && total == 6);
    xodk_zip_extract_report report{};
    size_t progressCalls = 0;
    Check("zip C: extract", xodk_zip_extract_all(reader, (folder / "c_out").string().c_str(), &report, CountProgress, &progressCalls) == XODK_ZIP_SUCCESS &&
                                report.files_written == 1 && ReadWhole(folder / "c_out" / "a" / "b.txt") == "c data" && progressCalls >= 2);
    Check("zip C: check", xodk_zip_check_entries(reader, &report, nullptr, nullptr, nullptr) == XODK_ZIP_SUCCESS);
    xodk_zip_free_reader(reader);

    std::string stored = (folder / "c_stored.zip").string();
    progressCalls = 0;
    Check("zip C: a stored folder", xodk_zip_create_file(stored.c_str(), &writer) == XODK_ZIP_SUCCESS);
    xodk_zip_set_compression(writer, XODK_ZIP_STORE);
    Check("zip C: add a folder with progress", xodk_zip_add_folder(writer, (folder / "c_out").string().c_str(), "c", CountProgress, &progressCalls) ==
                                                       XODK_ZIP_SUCCESS &&
                                                   xodk_zip_finish(writer) == XODK_ZIP_SUCCESS && progressCalls >= 2);
    xodk_zip_free_writer(writer);
}

// --- The C API

void CheckCApi(const std::filesystem::path &folder)
{
    const char *text = "[a]\nkey = value ; note\nn = 0x10\n";
    xodk_ini_document *ini = xodk_ini_parse_text(text, std::char_traits<char>::length(text));
    char buffer[64];
    size_t length = 0;
    Check("C: get a value", xodk_ini_get_value(ini, "A", "KEY", buffer, sizeof(buffer), &length) && std::string(buffer) == "value" && length == 5);
    Check("C: a missing value", !xodk_ini_get_value(ini, "a", "none", buffer, sizeof(buffer), nullptr) && buffer[0] == '\0');
    Check("C: an integer", xodk_ini_get_integer_value(ini, "a", "n", 0) == 16);
    Check("C: a short buffer is cut and NUL-terminated", xodk_ini_get_string_value(ini, "a", "key", "", buffer, 3) == 5 && std::string(buffer) == "va");
    Check("C: set a value", xodk_ini_set_value(ini, "a", "key", "other") == XODK_INI_SUCCESS);
    xodk_ini_setting settings[] = {{"x", "1"}};
    Check("C: replace a section's keys", xodk_ini_replace_section_keys(ini, "b", settings, 1) == XODK_INI_SUCCESS);
    Check("C: section names", xodk_ini_count_section_names(ini) == 2 && xodk_ini_get_section_name(ini, 1, buffer, sizeof(buffer)) == 1 &&
                                  std::string(buffer) == "b");
    std::string whole(xodk_ini_write_text(ini, nullptr, 0) + 1, '\0');
    xodk_ini_write_text(ini, whole.data(), whole.size());
    whole.pop_back();
    Check("C: the text", whole, "[a]\nkey = other ; note\nn = 0x10\n\n[b]\nx = 1\n");
    std::string path = (folder / "c.ini").string();
    Check("C: save", xodk_ini_save_file(ini, path.c_str()) == XODK_INI_SUCCESS);
    xodk_ini_free_document(ini);
    xodk_ini_document *loaded = nullptr;
    Check("C: load", xodk_ini_load_file(path.c_str(), &loaded) == XODK_INI_SUCCESS && xodk_ini_has_key(loaded, "b", "x"));
    xodk_ini_free_document(loaded);
    Check("C: a missing file", xodk_ini_load_file((folder / "none.ini").string().c_str(), &loaded) == XODK_INI_FILE_NOT_FOUND && loaded == nullptr);

    xodk_json_document *json = nullptr;
    xodk_json_parse_error error{};
    const char *source = "{\"video\":{\"width\":640},\"name\":\"t\"}";
    Check("C: parse", xodk_json_parse_text(source, std::char_traits<char>::length(source), nullptr, &json, &error) == XODK_JSON_SUCCESS);
    xodk_json_value root = xodk_json_get_root(json);
    Check("C: a pointer", xodk_json_get_integer_value(xodk_json_find_by_pointer(root, "/video/width"), 0) == 640);
    Check("C: a string", xodk_json_get_string_value(xodk_json_get_member(root, "name"), "", buffer, sizeof(buffer)) == 1 && std::string(buffer) == "t");
    xodk_json_value list = xodk_json_set_array_member(root, "list");
    Check("C: append", xodk_json_append_real(list, 2.5) == XODK_JSON_SUCCESS && xodk_json_count_items(list) == 1);
    Check("C: a member name by index", xodk_json_get_member_name_at(root, 2, buffer, sizeof(buffer)) == 4 && std::string(buffer) == "list");
    Check("C: write", xodk_json_write_text(json, XODK_JSON_COMPACT, buffer, sizeof(buffer), &length) == XODK_JSON_SUCCESS &&
                          std::string(buffer) == "{\"video\":{\"width\":640},\"name\":\"t\",\"list\":[2.5]}");
    xodk_json_free_document(json);
    xodk_json_document *broken = nullptr;
    Check("C: a parse error", xodk_json_parse_text("[1,", 3, nullptr, &broken, &error) == XODK_JSON_INVALID_JSON && broken == nullptr &&
                                  error.line == 1 && error.reason[0] != '\0');
    xodk_json_document *created = xodk_json_create_array_document();
    Check("C: a new array", xodk_json_append_string(xodk_json_get_root(created), "x") == XODK_JSON_SUCCESS);
    Check("C: a missing value's type", xodk_json_get_type(xodk_json_get_element(xodk_json_get_root(created), 5)) == XODK_JSON_VALUE_MISSING);
    xodk_json_free_document(created);
}

}  // namespace

int main()
{
    std::filesystem::path folder = MakeFolder();
    CheckIniRoundTrip();
    CheckIniReading();
    CheckIniTypedValues();
    CheckIniSetValue();
    CheckIniInvalid();
    CheckIniKeysAndSections();
    CheckIniFiles(folder);
    CheckJsonReading();
    CheckJsonErrors();
    CheckJsonChanging();
    CheckJsonFiles(folder);
    CheckSafeSave(folder);
    CheckZipWriteAndRead(folder);
    CheckZipFromPython(folder);
    CheckZipCompressionAndProgress(folder);
    CheckZipCApi(folder);
    CheckCApi(folder);
    std::filesystem::remove_all(folder);
    std::printf("files_host: %d failed\n", failures);
    return failures;
}
