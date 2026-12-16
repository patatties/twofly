#include "atom.h"

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <cstring>

namespace atom {

namespace {

void Utf8(unsigned long c, std::string* out) {
    if (c == 0 || c > 0x10FFFF || (c >= 0xD800 && c <= 0xDFFF)) c = 0xFFFD;
    if (c < 0x80) *out += (char)c;
    else if (c < 0x800) *out += (char)(0xC0 | (c >> 6)), *out += (char)(0x80 | (c & 0x3F));
    else if (c < 0x10000)
        *out += (char)(0xE0 | (c >> 12)), *out += (char)(0x80 | ((c >> 6) & 0x3F)), *out += (char)(0x80 | (c & 0x3F));
    else
        *out += (char)(0xF0 | (c >> 18)), *out += (char)(0x80 | ((c >> 12) & 0x3F)),
            *out += (char)(0x80 | ((c >> 6) & 0x3F)), *out += (char)(0x80 | (c & 0x3F));
}

// &lt; &#39; &#x1F600; and the like; anything else stays as it is.
std::string Decode(const std::string& s) {
    static const std::pair<const char*, const char*> named[] = {
        {"lt", "<"}, {"gt", ">"}, {"amp", "&"}, {"quot", "\""}, {"apos", "'"}, {"nbsp", "\xC2\xA0"}};
    std::string out;
    for (size_t i = 0; i < s.size(); ++i) {
        const size_t semi = s[i] == '&' ? s.find(';', i) : std::string::npos;
        if (semi == std::string::npos || semi - i > 10) {
            out += s[i];
            continue;
        }
        const std::string name = s.substr(i + 1, semi - i - 1);
        bool done = false;
        if (name.size() > 1 && name[0] == '#') {
            const bool hex = name[1] == 'x' || name[1] == 'X';
            char* end = nullptr;
            const unsigned long c = std::strtoul(name.c_str() + (hex ? 2 : 1), &end, hex ? 16 : 10);
            if (end && !*end && name.size() > (hex ? 2u : 1u)) Utf8(c, &out), done = true;
        } else {
            for (const auto& n : named)
                if (name == n.first) out += n.second, done = true;
        }
        if (done) i = semi;
        else out += s[i];
    }
    return out;
}

// The text between <name ...> and </name>, from at on. at moves past it.
bool Element(const std::string& s, const char* name, size_t* at, std::string* text) {
    const std::string open = std::string("<") + name, close = std::string("</") + name + ">";
    for (size_t b = s.find(open, *at); b != std::string::npos; b = s.find(open, b + 1)) {
        const char after = b + open.size() < s.size() ? s[b + open.size()] : 0;
        if (after != '>' && after != ' ' && after != '/') continue;  // <entryfoo>
        const size_t gt = s.find('>', b);
        if (gt == std::string::npos) return false;
        if (s[gt - 1] == '/') {  // <content/>
            text->clear();
            *at = gt + 1;
            return true;
        }
        const size_t e = s.find(close, gt);
        if (e == std::string::npos) return false;
        *text = s.substr(gt + 1, e - gt - 1);
        *at = e + close.size();
        return true;
    }
    return false;
}

std::string Attribute(const std::string& tag, const char* name) {
    const std::string key = std::string(name) + "=";
    for (size_t p = tag.find(key); p != std::string::npos; p = tag.find(key, p + 1)) {
        if (p && tag[p - 1] != ' ' && tag[p - 1] != '\t' && tag[p - 1] != '\n') continue;  // data-href=
        const size_t v = p + key.size();
        if (v >= tag.size()) return {};
        const char q = tag[v];
        if (q != '"' && q != '\'') return Decode(tag.substr(v, tag.find_first_of(" >", v) - v));
        const size_t e = tag.find(q, v + 1);
        return e == std::string::npos ? std::string() : Decode(tag.substr(v + 1, e - v - 1));
    }
    return {};
}

// What PlainText would read as markup is written with a backslash, which it takes away again.
std::string Escape(const std::string& s) {
    std::string out;
    for (char c : s) {
        if (std::strchr("\\`*_[]<>#+-!~|&", c) && c) out += '\\';
        out += c;
    }
    return out;
}

struct List {
    bool numbered = false;
    int count = 0;
};

class Writer {
public:
    std::string out;
    std::vector<List> lists;
    bool pre = false;

    std::string Indent() const { return std::string(lists.empty() ? 0 : 2 * (lists.size() - 1) + 2, ' '); }

    void TrimLine() {
        while (!out.empty() && out.back() == ' ') out.pop_back();
    }
    bool AtLineStart() const { return out.empty() || out.back() == '\n'; }
    void NewLine() {
        TrimLine();
        if (!out.empty() && out.back() != '\n') out += '\n';
    }
    void BlankLine() {
        NewLine();
        if (!out.empty() && out.compare(out.size() - std::min<size_t>(out.size(), 2), 2, "\n\n") != 0) out += '\n';
    }
    // Text between tags: runs of white space are one space, and none at the start of a line.
    void Text(const std::string& raw) {
        const std::string s = Decode(raw);
        if (pre) {
            out += s;
            return;
        }
        std::string t = Collapse(s);
        if (AtLineStart() || (!out.empty() && out.back() == ' ')) {
            const size_t b = t.find_first_not_of(' ');
            if (b == std::string::npos) return;
            t = t.substr(b);
            if (AtLineStart()) t = Indent() + Escape(t);
            else t = Escape(t);
        } else {
            t = Escape(t);
        }
        out += t;
    }
    static std::string Collapse(const std::string& s) {
        std::string t;
        for (char c : s) {
            const bool space = c == ' ' || c == '\n' || c == '\r' || c == '\t';
            if (space) {
                if (t.empty() || t.back() != ' ') t += ' ';
            } else {
                t += c;
            }
        }
        return t;
    }
};

}  // namespace

std::string HtmlToMarkdown(const std::string& html) {
    Writer w;
    struct Link {
        std::string href;
        bool plain = true;
    };
    std::vector<Link> links;
    size_t i = 0;
    while (i < html.size()) {
        const size_t lt = html.find('<', i);
        w.Text(html.substr(i, (lt == std::string::npos ? html.size() : lt) - i));
        if (lt == std::string::npos) break;
        const size_t gt = html.find('>', lt);
        if (gt == std::string::npos) break;  // cut off
        const std::string tag = html.substr(lt + 1, gt - lt - 1);
        i = gt + 1;
        const bool close = !tag.empty() && tag[0] == '/';
        std::string name;
        for (size_t p = close ? 1 : 0; p < tag.size() && std::isalnum((unsigned char)tag[p]); ++p)
            name += (char)std::tolower((unsigned char)tag[p]);
        if (name.empty()) continue;  // <!-- -->, <!DOCTYPE>
        if (!close && (name == "script" || name == "style")) {  // never in GitHub's HTML; nothing of it is text
            const size_t e = html.find("</" + name, i);
            i = e == std::string::npos ? html.size() : html.find('>', e) + 1;
            if (i == 0) i = html.size();
            continue;
        }
        if (w.pre && name != "pre") continue;  // <span> of the colours in code
        if (name.size() == 2 && name[0] == 'h' && name[1] >= '1' && name[1] <= '6') {
            w.BlankLine();
            if (!close) w.out += std::string(name[1] - '0', '#') + " ";
        } else if (name == "p" || name == "div" || name == "blockquote" || name == "summary" || name == "details" ||
                   name == "table") {
            if (w.lists.empty()) w.BlankLine();
            else w.NewLine();
        } else if (name == "br" || name == "tr") {
            w.NewLine();
        } else if (name == "td" || name == "th") {
            if (!close && !w.AtLineStart()) w.out += " | ";
        } else if (name == "hr") {
            w.BlankLine();
            w.out += "---\n\n";
        } else if (name == "ul" || name == "ol") {
            if (close && !w.lists.empty()) w.lists.pop_back();
            else if (!close) w.lists.push_back({name == "ol", 0});
            w.NewLine();
            if (w.lists.empty()) w.BlankLine();
        } else if (name == "li") {
            w.NewLine();
            if (!close && !w.lists.empty()) {
                List& l = w.lists.back();
                const std::string in(2 * (w.lists.size() - 1), ' ');
                w.out += l.numbered ? in + std::to_string(++l.count) + ". " : in + "- ";
            }
        } else if (name == "pre") {
            w.NewLine();
            w.out += "```\n";
            w.pre = !close;
            if (close) w.out += "\n";
        } else if (name == "a") {
            if (!close) {
                const std::string cls = Attribute(tag, "class"), href = Attribute(tag, "href");
                const bool plain = href.empty() || cls.find("commit-link") != std::string::npos ||
                                   cls.find("issue-link") != std::string::npos ||
                                   cls.find("user-mention") != std::string::npos || href[0] == '#';
                links.push_back({href, plain});
                if (!plain) w.out += "[";
            } else if (!links.empty()) {
                if (!links.back().plain) w.out += "](" + links.back().href + ")";
                links.pop_back();
            }
        } else if (name == "img" && !close) {
            const std::string alt = Writer::Collapse(Attribute(tag, "alt"));
            if (!alt.empty()) w.out += "![" + Escape(alt) + "](picture)";
        }
    }
    w.NewLine();
    std::string out;  // no space at the end of a line, no more than one empty line
    size_t p = 0;
    while (p < w.out.size()) {
        size_t e = w.out.find('\n', p);
        if (e == std::string::npos) e = w.out.size();
        std::string line = w.out.substr(p, e - p);
        while (!line.empty() && line.back() == ' ') line.pop_back();
        p = e + 1;
        if (line.empty() && (out.empty() || out.compare(out.size() - std::min<size_t>(out.size(), 2), 2, "\n\n") == 0))
            continue;
        out += line + "\n";
    }
    while (!out.empty() && out.back() == '\n') out.pop_back();
    return out;
}

bool Parse(const std::string& xml, std::vector<Entry>* out) {
    out->clear();
    if (xml.find("<feed") == std::string::npos || xml.find("</feed>") == std::string::npos) return false;
    size_t at = 0;
    std::string entry;
    while (Element(xml, "entry", &at, &entry)) {
        Entry e;
        size_t p = 0;
        std::string id, content;
        if (!Element(entry, "id", &p, &id)) continue;
        const size_t slash = id.rfind('/');
        e.tag = Decode(slash == std::string::npos ? id : id.substr(slash + 1));
        p = 0;
        if (Element(entry, "updated", &p, &e.updated)) e.updated = e.updated.substr(0, 20);
        p = 0;
        if (Element(entry, "content", &p, &content)) e.notes = HtmlToMarkdown(Decode(content));
        if (e.notes == "No content.") e.notes.clear();
        out->push_back(e);
    }
    return true;
}

}  // namespace atom
