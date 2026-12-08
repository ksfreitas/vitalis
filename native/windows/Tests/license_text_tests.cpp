// Tests of the license text read for the About page (Platform/LicenseText): the byte order mark, the line endings, the
// missing, empty, invalid and oversized files, a file longer than one read chunk, the non-ASCII text, and the name of the
// notices file. Each test writes its file in the temp folder and removes it when the test ends.
//
// The expected texts use \u escapes for the non-ASCII letters: the source files have no byte order mark, so the compiler
// may read literal UTF-8 with the wrong code page. The bytes of the files are \x escapes, split where a hex digit would
// otherwise follow the escape.
#include "TestHarness.h"

#include "Platform/LicenseText.h"

#include <chrono>
#include <cstddef>
#include <filesystem>
#include <fstream>
#include <string>
#include <system_error>

namespace {

// A path in the temp folder that no other test uses: the clock and a counter make the name unique. No file is created.
std::filesystem::path UniqueTempPath()
{
    static int counter = 0;
    ++counter;
    const std::wstring stamp = std::to_wstring(std::chrono::steady_clock::now().time_since_epoch().count());
    return std::filesystem::temp_directory_path() /
           (L"vitalis-license-test-" + stamp + L"-" + std::to_wstring(counter) + L".md");
}

// A file with the given bytes in the temp folder. The file is removed when the object goes out of scope.
class TempFile {
public:
    explicit TempFile(const std::string& bytes) : path_(UniqueTempPath())
    {
        std::ofstream out(path_, std::ios::binary);
        out.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
        // close() flushes the buffer, so a write that failed at the end is seen here and not after the check.
        out.close();
        CHECK(out.good());
    }

    ~TempFile()
    {
        std::error_code error;
        std::filesystem::remove(path_, error);
    }

    TempFile(const TempFile&) = delete;
    TempFile& operator=(const TempFile&) = delete;

    const std::filesystem::path& path() const { return path_; }

private:
    std::filesystem::path path_;
};

}  // namespace

TEST(license_text_drops_the_utf8_byte_order_mark)
{
    const TempFile file(std::string("\xEF\xBB\xBF") + "Notice");
    CHECK_EQ(vitalis::settings::ReadLicenseText(file.path()), std::wstring(L"Notice"));
}

TEST(license_text_turns_crlf_and_lf_into_one_carriage_return)
{
    const TempFile file(std::string("first\r\nsecond\nthird\r\n"));
    CHECK_EQ(vitalis::settings::ReadLicenseText(file.path()), std::wstring(L"first\rsecond\rthird\r"));
}

TEST(license_text_of_a_missing_file_is_empty)
{
    CHECK(vitalis::settings::ReadLicenseText(UniqueTempPath()).empty());
}

TEST(license_text_of_an_empty_file_is_empty)
{
    const TempFile file{ std::string() };
    CHECK(std::filesystem::exists(file.path()));
    CHECK(vitalis::settings::ReadLicenseText(file.path()).empty());
}

TEST(license_text_of_invalid_utf8_is_empty)
{
    // A 0xFF byte is never valid UTF-8, so the whole text is refused.
    const TempFile file(std::string("Notice \xFF text"));
    CHECK(std::filesystem::exists(file.path()));
    CHECK(vitalis::settings::ReadLicenseText(file.path()).empty());
}

TEST(license_text_keeps_non_ascii_letters)
{
    // "Licen\u00e7a \u2014 MIT" in UTF-8: the c cedilla is C3 A7 and the em dash is E2 80 94.
    const TempFile file(std::string("Licen\xC3\xA7" "a \xE2\x80\x94 MIT"));
    CHECK_EQ(vitalis::settings::ReadLicenseText(file.path()), std::wstring(L"Licen\u00e7a \u2014 MIT"));
}

// The file is read in chunks of 4096 bytes. Three chunks and 17 more bytes must come back whole, with the last 17 bytes.
TEST(license_text_reads_a_file_longer_than_one_chunk)
{
    const TempFile file(std::string(3 * 4096, 'a') + "0123456789ABCDEFG");
    CHECK(std::filesystem::exists(file.path()));
    const std::wstring text = vitalis::settings::ReadLicenseText(file.path());
    CHECK_EQ(text.size(), std::size_t{3 * 4096 + 17});
    CHECK(text == std::wstring(3 * 4096, L'a') + L"0123456789ABCDEFG");
}

// A file above kLicenseTextMaxBytes is not read: its text is empty, as for a missing file.
TEST(license_text_above_the_cap_is_empty)
{
    const TempFile file(std::string(vitalis::settings::kLicenseTextMaxBytes + 1, 'a'));
    CHECK(std::filesystem::exists(file.path()));
    CHECK(vitalis::settings::ReadLicenseText(file.path()).empty());
}

TEST(license_file_is_named_in_the_licenses_folder)
{
    const std::filesystem::path folder = L"C:\\app\\licenses";
    const std::filesystem::path file = vitalis::settings::LicenseFileIn(folder);
    CHECK(file.parent_path() == folder);
    CHECK_EQ(file.filename().wstring(), std::wstring(L"THIRD-PARTY-NOTICES.md"));
}
