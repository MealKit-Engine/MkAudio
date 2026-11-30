#include "mkkit/KitText.h"

#include "mkkit/Strings.h"

namespace mkkit {
namespace {

constexpr Translation kKorean[] = {
    // Command table, palette and shortcuts list
    {"Command Palette", "명령 팔레트"},
    {"Keyboard Shortcuts", "단축키"},
    {"Type a command or name", "명령이나 이름을 입력하세요"},
    {"Nothing found", "찾은 것이 없어요"},
    {"Click a shortcut, then press the new keys. Backspace removes it, Esc cancels.",
     "단축키를 누르고 새 키를 입력하세요. Backspace는 지우기, Esc는 취소예요."},
    {"%s is used by %s. Use it for %s instead?", "%s 키는 %s에서 쓰고 있어요. %s에 쓸까요?"},
    {"OK", "확인"},
    {"Cancel", "취소"},
    {"Search", "검색"},
    {"Same shortcut as %s", "%s와 같은 단축키예요"},
    {"Press a key...", "키를 누르세요..."},
    {"Reset to the default shortcut", "기본 단축키로 되돌리기"},
    {"No shortcut matches", "맞는 단축키가 없어요"},
    {"Command", "명령"},
    // Search, notices and jobs
    {"Nothing matches", "맞는 것이 없어요"},
    {"%d s", "%d초"},
    {"Hide", "숨기기"},
    {"Copy", "복사"},
    {"File", "파일"},
    {"Edit", "편집"},
    {"View", "보기"},
    {"Window", "창"},
};

const Strings& table() {
    static const Strings strings(kKorean);
    return strings;
}

} // namespace

const char* kitText(const char* english) { return table().tr(english); }
bool hasKitText(const char* english) { return table().has(english); }

} // namespace mkkit
