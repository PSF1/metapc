/* The update notice of the machine manager (src/wx-ui/release-check.cc): which GitHub release,
   if any, is newer than the running MetaPC. */

#include "release-check.h"

#include <stdio.h>

static int failures = 0;

#define CHECK(cond)                                                                                                    \
        do {                                                                                                           \
                if (!(cond)) {                                                                                         \
                        printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);                                         \
                        failures++;                                                                                    \
                }                                                                                                      \
        } while (0)

static int cmp(const char *a, const char *b) {
        bool known;
        int c = version_compare(a, b, &known);
        return known ? c : 99;
}

static void test_versions() {
        CHECK(cmp("v1.0.0", "v1.0.0") == 0);
        CHECK(cmp("v1.0.1", "v1.0.0") == 1);
        CHECK(cmp("1.2", "v1.2.0") == 0);
        CHECK(cmp("v1.10.0", "v1.9.0") == 1);
        CHECK(cmp("v1.0.0-beta.6", "v1.0.0") == -1);
        CHECK(cmp("v1.0.0", "v1.0.0-beta.6") == 1);
        CHECK(cmp("v1.0.0-beta.10", "v1.0.0-beta.9") == 1);
        CHECK(cmp("v1.0.0-beta.6", "v1.0.0-rc.1") == -1);
        CHECK(cmp("v1.0.0-beta", "v1.0.0-beta.1") == -1);
        CHECK(cmp("v1.0.0-beta.6 build 1a2b3c4d", "v1.0.0-beta.6") == 0);
        CHECK(cmp(" V2 build x", "v1.9") == 1);
        /* Builds not made from a tag, and PCem's old tags, are not versions. */
        CHECK(cmp("vNext build 1a2b3c4d", "v1.0.0") == 99);
        CHECK(cmp("v18-rc1", "v1.0.0") == 1);
        CHECK(cmp("v1..0", "v1.0") == 99);
        CHECK(cmp("", "v1.0") == 99);
}

static const char *RELEASES = R"([
  {"tag_name": "v1.1.0-beta.1", "html_url": "https://example/b1", "draft": false, "prerelease": true},
  {"tag_name": "v1.2.0", "html_url": "https://example/120d", "draft": true, "prerelease": false},
  {"tag_name": "v1.0.1", "html_url": "https://example/101", "draft": false, "prerelease": false},
  {"tag_name": "v1.0.0", "html_url": "https://example/100", "draft": false, "prerelease": false},
  {"tag_name": "v1.0.0-beta.6", "html_url": "https://example/b6", "draft": false, "prerelease": true},
  {"tag_name": "v18-rc1", "html_url": "https://example/pcem", "draft": false, "prerelease": true},
  {"tag_name": "v17", "html_url": "https://example/pcem17", "draft": false, "prerelease": false},
  {"tag_name": "nightly", "html_url": "https://example/n", "draft": false, "prerelease": false}
])";

static void test_newer() {
        ReleaseInfo r;

        /* A stable user hears of stable releases only; drafts never. */
        CHECK(release_check_newer(RELEASES, "v1.0.0 build 1a2b3c4d", r));
        CHECK(r.tag == "v1.0.1" && r.url == "https://example/101");
        CHECK(!release_check_newer(RELEASES, "v1.0.1", r));
        CHECK(!release_check_newer(RELEASES, "v1.1.0", r));

        /* A beta user hears of the newest of both. PCem's old tags (v17, v18-rc1) are not MetaPC
           releases: only vX.Y.Z tags are. */
        CHECK(release_check_newer(RELEASES, "v1.0.0-beta.6 build 1a2b3c4d", r));
        CHECK(r.tag == "v1.1.0-beta.1" && r.url == "https://example/b1");
        CHECK(release_check_newer(RELEASES, "v1.0.1-beta.1", r) && r.tag == "v1.1.0-beta.1");
        CHECK(!release_check_newer(RELEASES, "v1.1.0-beta.1", r));

        /* A release marked pre-release counts as one even with a plain tag. */
        CHECK(release_check_newer(R"([{"tag_name": "v2.0.0", "html_url": "u", "prerelease": true}])", "v1.0.0", r) ==
              false);

        /* Local builds, and answers that are not a list of releases, say nothing. */
        CHECK(!release_check_newer(RELEASES, "vNext build 1a2b3c4d", r));
        CHECK(!release_check_newer(R"({"message": "API rate limit exceeded"})", "v1.0.0", r));
        CHECK(!release_check_newer("not json", "v1.0.0", r));
        CHECK(!release_check_newer("[]", "v1.0.0", r));
        CHECK(!release_check_newer(R"([{"tag_name": "v9.0.0"}])", "v1.0.0", r)); /* no page to send the user to */
}

int main() {
        test_versions();
        test_newer();
        if (failures) {
                printf("%d failure(s)\n", failures);
                return 1;
        }
        printf("release check: all passed\n");
        return 0;
}
