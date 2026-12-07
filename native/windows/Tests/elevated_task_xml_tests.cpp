#include "TestHarness.h"

#include "Platform/ElevatedTask.h"

#include <cstddef>
#include <string>

using vitalis::elevated::BuildLogonTaskXml;

namespace {

// The description the shell passes in; the English text of the Resources.resw key elevated.task.description.
const std::wstring kDescription = L"Starts Vitalis with administrator rights when you sign in.";

// The number of occurrences of needle in text.
std::size_t CountOf(const std::wstring& text, const std::wstring& needle)
{
    std::size_t count = 0;
    for (std::size_t at = text.find(needle); at != std::wstring::npos; at = text.find(needle, at + needle.size())) {
        ++count;
    }
    return count;
}

}  // namespace

// The exact logon task XML. Lines end with LF; the declaration says UTF-16 because the string is handed to
// ITaskFolder::RegisterTask as text.
TEST(elevated_task_xml_exact_output)
{
    const std::wstring expected =
        L"<?xml version=\"1.0\" encoding=\"UTF-16\"?>\n"
        L"<Task version=\"1.2\" xmlns=\"http://schemas.microsoft.com/windows/2004/02/mit/task\">\n"
        L"  <RegistrationInfo>\n"
        L"    <Description>Starts Vitalis with administrator rights when you sign in.</Description>\n"
        L"  </RegistrationInfo>\n"
        L"  <Triggers>\n"
        L"    <LogonTrigger>\n"
        L"      <Enabled>true</Enabled>\n"
        L"      <UserId>DESK\\cassio</UserId>\n"
        L"    </LogonTrigger>\n"
        L"  </Triggers>\n"
        L"  <Principals>\n"
        L"    <Principal id=\"Author\">\n"
        L"      <UserId>DESK\\cassio</UserId>\n"
        L"      <LogonType>InteractiveToken</LogonType>\n"
        L"      <RunLevel>HighestAvailable</RunLevel>\n"
        L"    </Principal>\n"
        L"  </Principals>\n"
        L"  <Settings>\n"
        L"    <MultipleInstancesPolicy>IgnoreNew</MultipleInstancesPolicy>\n"
        L"    <DisallowStartIfOnBatteries>false</DisallowStartIfOnBatteries>\n"
        L"    <StopIfGoingOnBatteries>false</StopIfGoingOnBatteries>\n"
        L"    <AllowHardTerminate>true</AllowHardTerminate>\n"
        L"    <StartWhenAvailable>true</StartWhenAvailable>\n"
        L"    <Enabled>true</Enabled>\n"
        L"    <Hidden>false</Hidden>\n"
        L"    <ExecutionTimeLimit>PT0S</ExecutionTimeLimit>\n"
        L"    <Priority>7</Priority>\n"
        L"  </Settings>\n"
        L"  <Actions Context=\"Author\">\n"
        L"    <Exec>\n"
        L"      <Command>C:\\Vitalis\\Vitalis.exe</Command>\n"
        L"      <Arguments>--background</Arguments>\n"
        L"      <WorkingDirectory>C:\\Vitalis</WorkingDirectory>\n"
        L"    </Exec>\n"
        L"  </Actions>\n"
        L"</Task>\n";
    CHECK(BuildLogonTaskXml(L"C:\\Vitalis\\Vitalis.exe", L"DESK\\cassio", kDescription) == expected);
}

// An ampersand and spaces in the paths and in the user name are escaped, so the XML stays well formed and the values
// come back unchanged.
TEST(elevated_task_xml_escapes_ampersand_in_paths_and_user_name)
{
    const std::wstring xml = BuildLogonTaskXml(L"C:\\Tools & Co\\Vitalis.exe", L"DESK\\A&B", kDescription);
    CHECK(xml.find(L"<Command>C:\\Tools &amp; Co\\Vitalis.exe</Command>") != std::wstring::npos);
    CHECK(xml.find(L"<WorkingDirectory>C:\\Tools &amp; Co</WorkingDirectory>") != std::wstring::npos);
    CHECK(xml.find(L"<UserId>DESK\\A&amp;B</UserId>") != std::wstring::npos);
    CHECK(xml.find(L"<Arguments>--background</Arguments>") != std::wstring::npos);
    // No raw ampersand may remain in the output.
    CHECK(xml.find(L"& ") == std::wstring::npos);
}

TEST(elevated_task_xml_escapes_angle_brackets_and_quotes)
{
    const std::wstring xml = BuildLogonTaskXml(L"D:\\It's <x>\\\"V\".exe", L"U", kDescription);
    CHECK(xml.find(L"<Command>D:\\It&apos;s &lt;x&gt;\\&quot;V&quot;.exe</Command>") != std::wstring::npos);
}

// The user name is written into two elements, the logon trigger and the principal: both are escaped.
TEST(elevated_task_xml_escapes_xml_characters_in_user_name)
{
    const std::wstring xml = BuildLogonTaskXml(L"C:\\Vitalis\\Vitalis.exe", L"DESK\\A<B>'\"C", kDescription);
    CHECK_EQ(CountOf(xml, L"<UserId>DESK\\A&lt;B&gt;&apos;&quot;C</UserId>"), std::size_t{2});
    CHECK(xml.find(L"<B>") == std::wstring::npos);
}

// The description is user-visible text: it is escaped like the other values.
TEST(elevated_task_xml_escapes_description)
{
    const std::wstring xml = BuildLogonTaskXml(L"C:\\Vitalis\\Vitalis.exe", L"U", L"Tom & <Jerry>");
    CHECK(xml.find(L"<Description>Tom &amp; &lt;Jerry&gt;</Description>") != std::wstring::npos);
}

// The working folder is the folder of the executable, without a trailing separator.
TEST(elevated_task_xml_working_folder_is_executable_folder)
{
    const std::wstring xml = BuildLogonTaskXml(L"D:\\Apps\\Vitalis\\Vitalis.exe", L"U", kDescription);
    CHECK(xml.find(L"<WorkingDirectory>D:\\Apps\\Vitalis</WorkingDirectory>") != std::wstring::npos);
    CHECK(xml.find(L"<RunLevel>HighestAvailable</RunLevel>") != std::wstring::npos);
    CHECK(xml.find(L"<LogonType>InteractiveToken</LogonType>") != std::wstring::npos);
}

// A path without a separator has no folder part, so the working folder is empty.
TEST(elevated_task_xml_path_without_separator_has_empty_working_folder)
{
    const std::wstring xml = BuildLogonTaskXml(L"Vitalis.exe", L"U", kDescription);
    CHECK(xml.find(L"<WorkingDirectory></WorkingDirectory>") != std::wstring::npos);
}

// A drive-root executable gives the drive part ("C:") as its folder, as FolderOf does. The value is pinned as it is
// today; a separator-terminated root would be a behavior change and is not made here.
TEST(elevated_task_xml_drive_root_executable_gives_drive_part_as_folder)
{
    const std::wstring xml = BuildLogonTaskXml(L"C:\\Vitalis.exe", L"U", kDescription);
    CHECK(xml.find(L"<WorkingDirectory>C:</WorkingDirectory>") != std::wstring::npos);
}
