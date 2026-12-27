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
    {"Stop", "중지"},
    {"Stopping...", "멈추는 중..."},
    {"%d waiting", "%d개 대기 중"},
    {"Hide", "숨기기"},
    {"Copy", "복사"},
    {"File", "파일"},
    {"Edit", "편집"},
    {"View", "보기"},
    {"Window", "창"},
    // Panels
    {"Panels", "패널"},
    {"Maximize Panel", "패널 최대화"},
    {"Restore the layout", "레이아웃 되돌리기"},
    {"Restore the layout (double-click the tab)", "레이아웃 되돌리기 (탭 더블클릭)"},
    // Projects: start screen, project menu, "Open in"
    {"Recent projects", "최근 프로젝트"},
    {"Open folder...", "폴더 열기..."},
    {"No projects yet. Make one in MkManager, or open a folder.", "아직 프로젝트가 없어요. MkManager에서 만들거나 폴더를 여세요."},
    {"No project", "프로젝트 없음"},
    {"Open in", "다른 앱에서 열기"},
    {"MkEditor", "MkEditor"},
    {"This project's engine has no built editor on this computer", "이 프로젝트의 엔진에 빌드된 에디터가 이 컴퓨터에 없어요"},
    // Status bar and unsaved work
    {"%d unsaved", "저장 안 됨 %d개"},
    {"Save all", "모두 저장"},
    {"%d problem(s)", "문제 %d개"},
    {"Unsaved changes", "저장하지 않은 변경"},
    {"Save the changes?", "변경한 내용을 저장할까요?"},
    {"and %d more", "외 %d개"},
    {"Save", "저장"},
    {"Don't save", "저장 안 함"},
    // History panel
    {"History", "작업 내역"},
    {"Start", "처음"},
    {"No changes yet. Each one is listed here, and a click goes back to it.", "아직 변경한 내용이 없어요. 변경할 때마다 여기에 쌓이고, 클릭하면 그때로 돌아가요."},
    // Curve, gradient, timeline
    {"Double-click to add a point, drag to move it, right-click to remove it.", "더블클릭하면 점을 더하고, 끌면 옮기고, 오른쪽 클릭하면 지워요."},
    {"%g s", "%g초"},
    // Property grid
    {"Different values", "값이 서로 달라요"},
    {"Gives all of them the color of the last one", "모두 마지막 오브젝트의 색으로 바꿔요"},
    {"Outside the RGB range: shown with less chroma", "RGB 범위 밖: 채도를 낮춰 표시해요"},
    {"Back to the default", "기본값으로 되돌리기"},
    // Recovery after a crash
    {"Unsaved work", "저장하지 않은 작업"},
    {"The program ended without saving. Recover the changes?", "저장하지 않고 프로그램이 끝났어요. 변경한 내용을 복구할까요?"},
    {"Kept %s", "%s에 보관"},
    {"* The file has changed since. Saving the recovered version replaces it.", "* 그 뒤에 파일이 바뀌었어요. 복구한 내용을 저장하면 파일을 덮어써요."},
    {"%s ended unexpectedly the last time. Click to see the report.", "%s 앱이 지난번에 예기치 않게 종료됐어요. 클릭하면 보고서를 볼 수 있어요."},
    {"Recover", "복구"},
    {"Delete", "삭제"},
    {"Ask later", "나중에 묻기"},
    {"Unsaved work can't be kept for recovery (disk full or no access). Save often.", "복구용으로 작업을 보관할 수 없어요 (디스크가 가득 찼거나 접근할 수 없음). 자주 저장하세요."},
};

const Strings& table() {
    static const Strings strings(kKorean);
    return strings;
}

} // namespace

const char* kitText(const char* english) { return table().tr(english); }
bool hasKitText(const char* english) { return table().has(english); }

} // namespace mkkit
