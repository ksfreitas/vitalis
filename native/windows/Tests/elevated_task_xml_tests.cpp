#include "TestHarness.h"

#include "Platform/ElevatedTask.h"

#include <string>

using vitalis::elevated::BuildLogonTaskXml;

// The exact logon task XML. Lines end with LF; the declaration says UTF-16 because the string is handed to
// ITaskFolder::RegisterTask as text.
TEST(elevated_task_xml_exact_output)
{
    const std::wstring expected =
        L"<?xml version=\"1.0\" encoding=\"UTF-16\"?>\n"
        L"<Task version=\"1.2\" xmlns=\"http://schemas.microsoft.com/windows/2004/02/mit/task\">\n"
        L"  <RegistrationInfo>\n"
        L"    <Description>Starts Vitalis elevated at sign-in (optional elevated mode, ADR 0010).</Description>\n"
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
    CHECK(BuildLogonTaskXml(L"C:\\Vitalis\\Vitalis.exe", L"DESK\\cassio") == expected);
}

// An ampersand, a space and the other XML-special characters in the paths and the user name are escaped, so the XML
// stays well formed and the values come back unchanged.
TEST(elevated_task_xml_escapes_ampersand_and_spaces_in_paths)
{
    const std::wstring xml = BuildLogonTaskXml(L"C:\\Tools & Co\\Vitalis.exe", L"DESK\\A&B");
    CHECK(xml.find(L"<Command>C:\\Tools &amp; Co\\Vitalis.exe</Command>") != std::wstring::npos);
    CHECK(xml.find(L"<WorkingDirectory>C:\\Tools &amp; Co</WorkingDirectory>") != std::wstring::npos);
    CHECK(xml.find(L"<UserId>DESK\\A&amp;B</UserId>") != std::wstring::npos);
    CHECK(xml.find(L"<Arguments>--background</Arguments>") != std::wstring::npos);
    // No raw ampersand may remain in the output.
    CHECK(xml.find(L"& ") == std::wstring::npos);
}

TEST(elevated_task_xml_escapes_angle_brackets_and_quotes)
{
    const std::wstring xml = BuildLogonTaskXml(L"D:\\It's <x>\\\"V\".exe", L"U");
    CHECK(xml.find(L"<Command>D:\\It&apos;s &lt;x&gt;\\&quot;V&quot;.exe</Command>") != std::wstring::npos);
}

// The working folder is the folder of the executable, without a trailing separator.
TEST(elevated_task_xml_working_folder_is_executable_folder)
{
    const std::wstring xml = BuildLogonTaskXml(L"D:\\Apps\\Vitalis\\Vitalis.exe", L"U");
    CHECK(xml.find(L"<WorkingDirectory>D:\\Apps\\Vitalis</WorkingDirectory>") != std::wstring::npos);
    CHECK(xml.find(L"<RunLevel>HighestAvailable</RunLevel>") != std::wstring::npos);
    CHECK(xml.find(L"<LogonType>InteractiveToken</LogonType>") != std::wstring::npos);
}
