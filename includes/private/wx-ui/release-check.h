/* MetaPC - is there a newer release on GitHub? The decision only: fetching the list and telling
   the user is the machine manager's (wx-manager.cc). */
#ifndef _RELEASE_CHECK_H_
#define _RELEASE_CHECK_H_

#include <string>

#define RELEASE_CHECK_URL "https://api.github.com/repos/PSF1/metapc/releases?per_page=30"

/* Compares two MetaPC versions ("v1.0.0-beta.6", "1.2", "v1.0.0 build 1a2b3c4d"; what follows a
   space is ignored): -1, 0 or 1. *known is false, and the result 0, when either is not a version
   (a build that was not made from a tag is "vNext"). A pre-release comes before its release. */
int version_compare(const std::string &a, const std::string &b, bool *known);

struct ReleaseInfo {
        std::string tag; /* "v1.0.0" */
        std::string url; /* its page on GitHub */
};

/* From GitHub's list of releases (the JSON of RELEASE_CHECK_URL), the newest one newer than
   current. Drafts are left out, and so are pre-releases unless current is one: a user of
   the stable versions is not told about betas. False if there is none, or current is not a
   version, or the JSON is not a list of releases. */
bool release_check_newer(const std::string &releases_json, const std::string &current, ReleaseInfo &out);

#endif /* _RELEASE_CHECK_H_ */
