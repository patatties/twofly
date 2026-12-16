#pragma once
// GitHub's release feed (github.com/<owner>/<repo>/releases.atom): the newest 10 releases with their notes as HTML.
// Unlike api.github.com it has no limit of 60 requests per hour, so CHECK FOR UPDATES reads this (src/releases.cpp).
// It does not say which release is a pre-release, and it never holds more than 10. No Windows code: plain text in, out.
#include <string>
#include <vector>

namespace atom {

struct Entry {
    std::string tag;      // as written by the maker, "v0.4.4"
    std::string updated;  // "2026-12-14T00:15:12Z": the last change of the release, not when it was published
    std::string notes;    // the notes as markdown, for releases::PlainText
};

// False when this is not a feed (a login page, an error page, cut off).
bool Parse(const std::string& xml, std::vector<Entry>* out);

// GitHub's HTML of release notes back to markdown that releases::PlainText turns into the same text as the notes the
// maker wrote. Links to commits, issues and people become their text only.
std::string HtmlToMarkdown(const std::string& html);

}  // namespace atom
