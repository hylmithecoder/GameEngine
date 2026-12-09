#include "../../../include/core_engine/ScriptApiDocs.hpp"
#include <algorithm>
#include <cctype>
#include <fstream>
#include <set>
#include <sstream>
#include <system_error>

namespace ilmeee {
namespace fs = std::filesystem;
using json = nlohmann::json;

namespace {

constexpr size_t kMaxHeaderBytes = 512 * 1024;
constexpr const char *kUriOverview = "ilmeee://scripting-api/overview";
constexpr const char *kUriFull = "ilmeee://scripting-api/full";
constexpr const char *kUriHeaderPrefix = "ilmeee://scripting-api/header/";

std::string Trim(std::string_view s) {
  size_t b = 0;
  while (b < s.size() && std::isspace(static_cast<unsigned char>(s[b])))
    ++b;
  size_t e = s.size();
  while (e > b && std::isspace(static_cast<unsigned char>(s[e - 1])))
    --e;
  return std::string(s.substr(b, e - b));
}

std::string CollapseSpaces(std::string_view s) {
  std::string out;
  out.reserve(s.size());
  bool prevSpace = false;
  for (char c : s) {
    if (std::isspace(static_cast<unsigned char>(c))) {
      if (!out.empty() && !prevSpace)
        out.push_back(' ');
      prevSpace = true;
    } else {
      out.push_back(c);
      prevSpace = false;
    }
  }
  if (!out.empty() && out.back() == ' ')
    out.pop_back();
  return out;
}

std::string Lowercase(std::string s) {
  std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) {
    return static_cast<char>(std::tolower(c));
  });
  return s;
}

bool ContainsICase(const std::string &haystack, const std::string &needleLower) {
  if (needleLower.empty())
    return true;
  return Lowercase(haystack).find(needleLower) != std::string::npos;
}

bool IsIdentStart(char c) {
  return std::isalpha(static_cast<unsigned char>(c)) || c == '_';
}

bool IsIdentChar(char c) {
  return std::isalnum(static_cast<unsigned char>(c)) || c == '_';
}

std::string FirstLine(const std::string &text) {
  const auto nl = text.find('\n');
  return nl == std::string::npos ? text : text.substr(0, nl);
}

std::string JoinComment(const std::vector<std::string> &lines) {
  std::string out;
  for (const auto &l : lines) {
    if (!out.empty())
      out.push_back('\n');
    out += l;
  }
  return out;
}

bool ReadTextFile(const fs::path &path, std::string &out, std::string &error) {
  std::error_code ec;
  if (fs::is_symlink(path, ec)) {
    error = "Refusing to read symlink: " + path.filename().string();
    return false;
  }
  if (!fs::is_regular_file(path, ec)) {
    error = "Missing header: " + path.filename().string();
    return false;
  }
  const auto bytes = fs::file_size(path, ec);
  if (ec || bytes > kMaxHeaderBytes) {
    error = "Header exceeds size limit: " + path.filename().string();
    return false;
  }
  std::ifstream in(path, std::ios::binary);
  if (!in) {
    error = "Could not open header: " + path.filename().string();
    return false;
  }
  std::ostringstream ss;
  ss << in.rdbuf();
  out = ss.str();
  return true;
}

// Strips // and /* */ comments from a single source line while respecting
// string and character literals. Returns the code fragment and any trailing //
// comment text (trimmed of the leading "//" and single leading space).
void StripLineComments(const std::string &line, std::string &code,
                       std::string &comment, bool &inBlockComment) {
  code.clear();
  comment.clear();
  bool inString = false;
  bool inChar = false;
  bool escaped = false;
  for (size_t i = 0; i < line.size(); ++i) {
    const char c = line[i];
    const char next = (i + 1 < line.size()) ? line[i + 1] : '\0';
    if (inBlockComment) {
      if (c == '*' && next == '/') {
        inBlockComment = false;
        ++i;
      }
      continue;
    }
    if (inString) {
      code.push_back(c);
      if (escaped) {
        escaped = false;
      } else if (c == '\\') {
        escaped = true;
      } else if (c == '"') {
        inString = false;
      }
      continue;
    }
    if (inChar) {
      code.push_back(c);
      if (escaped) {
        escaped = false;
      } else if (c == '\\') {
        escaped = true;
      } else if (c == '\'') {
        inChar = false;
      }
      continue;
    }
    if (c == '"') {
      inString = true;
      code.push_back(c);
      continue;
    }
    if (c == '\'') {
      inChar = true;
      code.push_back(c);
      continue;
    }
    if (c == '/' && next == '/') {
      std::string raw = line.substr(i + 2);
      if (!raw.empty() && raw[0] == '/')
        raw.erase(0, 1); // support /// doc comments too
      comment = Trim(raw);
      break;
    }
    if (c == '/' && next == '*') {
      inBlockComment = true;
      ++i;
      continue;
    }
    code.push_back(c);
  }
}

struct EnumValueDoc {
  std::string name;
  std::string value;
  std::string doc;
};

struct EnumDoc {
  std::string name;
  std::string qualifiedName;
  std::string header;
  std::string doc;
  std::vector<EnumValueDoc> values;
};

struct MemberDoc {
  std::string text; // method signature or field declaration
  std::string doc;
};

struct TypeDoc {
  std::string name;
  std::string qualifiedName;
  std::string kind; // "class" or "struct"
  std::string header;
  std::string templateHeader;
  std::vector<std::string> bases;
  std::string doc;
  std::vector<MemberDoc> fields;
  std::vector<MemberDoc> methods;
  std::vector<EnumDoc> nestedEnums;
};

struct AliasDoc {
  std::string name;
  std::string target;
  std::string templateHeader;
  std::string header;
  std::string doc;
  bool scriptBuildOnly = false;
};

struct MacroDoc {
  std::string name;
  std::string signature;
  std::string header;
  std::string doc;
};

struct InspectorFieldTypeDoc {
  std::string cppType;
  std::string inspectorType;
  std::string header;
};

struct HeaderDoc {
  std::string path;
  std::string summary;
  std::string source;
};

struct ParsedSdk {
  int apiVersion = 0;
  std::vector<HeaderDoc> headers;
  std::vector<TypeDoc> types;
  std::vector<EnumDoc> enums;
  std::vector<AliasDoc> aliases;
  std::vector<MacroDoc> macros;
  std::vector<InspectorFieldTypeDoc> inspectorFieldTypes;
};

std::string QualifyName(const std::vector<std::string> &nsStack,
                        const std::string &name) {
  std::string out;
  for (const auto &ns : nsStack) {
    if (ns.empty())
      continue;
    if (!out.empty())
      out += "::";
    out += ns;
  }
  if (!out.empty())
    out += "::";
  out += name;
  return out;
}

bool InDetailNamespace(const std::vector<std::string> &nsStack) {
  for (const auto &ns : nsStack)
    if (ns == "detail" || ns.find("::detail") != std::string::npos)
      return true;
  return false;
}

// Strips a leading `template <...>` prefix (handling nested `<>`) and returns
// both the template header and the remaining declaration text.
void SplitTemplatePrefix(const std::string &in, std::string &templateHeader,
                         std::string &rest) {
  templateHeader.clear();
  rest = Trim(in);
  if (rest.rfind("template", 0) != 0)
    return;
  size_t pos = 8;
  while (pos < rest.size() &&
         std::isspace(static_cast<unsigned char>(rest[pos])))
    ++pos;
  if (pos >= rest.size() || rest[pos] != '<')
    return;
  int depth = 0;
  size_t end = pos;
  for (; end < rest.size(); ++end) {
    if (rest[end] == '<')
      ++depth;
    else if (rest[end] == '>') {
      --depth;
      if (depth == 0) {
        ++end;
        break;
      }
    }
  }
  if (depth != 0)
    return;
  templateHeader = CollapseSpaces(rest.substr(0, end));
  rest = Trim(rest.substr(end));
}

bool ParseNamespaceDecl(const std::string &stmt, std::string &nsName) {
  const std::string s = CollapseSpaces(stmt);
  if (s == "namespace") {
    nsName.clear();
    return true;
  }
  if (s.rfind("namespace ", 0) != 0)
    return false;
  std::string rest = Trim(s.substr(10));
  if (rest.rfind("inline ", 0) == 0)
    rest = Trim(rest.substr(7));
  if (rest.empty())
    return false;
  for (char c : rest) {
    if (!IsIdentChar(c) && c != ':')
      return false;
  }
  nsName = rest;
  return true;
}

bool ParseEnumDecl(const std::string &stmt, std::string &enumName) {
  const std::string s = CollapseSpaces(stmt);
  if (s.rfind("enum ", 0) != 0)
    return false;
  size_t pos = 5;
  auto nextToken = [&]() -> std::string {
    while (pos < s.size() && std::isspace(static_cast<unsigned char>(s[pos])))
      ++pos;
    size_t start = pos;
    while (pos < s.size() && IsIdentChar(s[pos]))
      ++pos;
    return s.substr(start, pos - start);
  };
  std::string tok = nextToken();
  if (tok == "class" || tok == "struct")
    tok = nextToken();
  if (tok.empty())
    return false;
  enumName = tok;
  return true;
}

struct ParsedTypeHeader {
  std::string templateHeader;
  std::string kind;
  std::string name;
  bool isSpecialization = false;
  std::string specializationArgs;
  std::vector<std::string> bases;
};

bool ParseTypeDecl(const std::string &stmt, ParsedTypeHeader &out) {
  out = {};
  std::string rest;
  SplitTemplatePrefix(stmt, out.templateHeader, rest);
  if (rest.rfind("class ", 0) == 0) {
    out.kind = "class";
    rest = Trim(rest.substr(6));
  } else if (rest.rfind("struct ", 0) == 0) {
    out.kind = "struct";
    rest = Trim(rest.substr(7));
  } else {
    return false;
  }
  // Skip attributes or export macros if any precede the name.
  if (rest.empty() || !IsIdentStart(rest[0]))
    return false;
  size_t pos = 0;
  while (pos < rest.size() && IsIdentChar(rest[pos]))
    ++pos;
  out.name = rest.substr(0, pos);
  while (pos < rest.size() &&
         std::isspace(static_cast<unsigned char>(rest[pos])))
    ++pos;

  // Check for template specialization arguments `<...>`.
  if (pos < rest.size() && rest[pos] == '<') {
    out.isSpecialization = true;
    int depth = 0;
    const size_t start = pos + 1;
    for (; pos < rest.size(); ++pos) {
      if (rest[pos] == '<')
        ++depth;
      else if (rest[pos] == '>') {
        --depth;
        if (depth == 0) {
          out.specializationArgs = CollapseSpaces(rest.substr(start, pos - start));
          ++pos;
          break;
        }
      }
    }
    while (pos < rest.size() &&
           std::isspace(static_cast<unsigned char>(rest[pos])))
      ++pos;
  }

  // Optional `final`
  if (rest.compare(pos, 5, "final") == 0 &&
      (pos + 5 == rest.size() || !IsIdentChar(rest[pos + 5]))) {
    pos += 5;
    while (pos < rest.size() &&
           std::isspace(static_cast<unsigned char>(rest[pos])))
      ++pos;
  }

  // Optional inheritance list `: public Foo, ...`
  if (pos < rest.size() && rest[pos] == ':') {
    ++pos;
    std::string baseList = Trim(rest.substr(pos));
    int angleDepth = 0;
    size_t partStart = 0;
    auto pushBase = [&](std::string b) {
      b = CollapseSpaces(b);
      for (const char *prefix : {"public ", "protected ", "private ", "virtual "}) {
        const size_t len = std::char_traits<char>::length(prefix);
        if (b.rfind(prefix, 0) == 0)
          b = Trim(b.substr(len));
      }
      if (!b.empty())
        out.bases.push_back(b);
    };
    for (size_t i = 0; i < baseList.size(); ++i) {
      if (baseList[i] == '<')
        ++angleDepth;
      else if (baseList[i] == '>' && angleDepth > 0)
        --angleDepth;
      else if (baseList[i] == ',' && angleDepth == 0) {
        pushBase(baseList.substr(partStart, i - partStart));
        partStart = i + 1;
      }
    }
    pushBase(baseList.substr(partStart));
  }
  return true;
}

bool ParseUsingAlias(const std::string &stmt, std::string &templateHeader,
                     std::string &name, std::string &target) {
  std::string rest;
  SplitTemplatePrefix(stmt, templateHeader, rest);
  if (rest.rfind("using ", 0) != 0)
    return false;
  rest = Trim(rest.substr(6));
  const auto eq = rest.find('=');
  if (eq == std::string::npos)
    return false;
  name = Trim(rest.substr(0, eq));
  target = CollapseSpaces(rest.substr(eq + 1));
  if (name.empty() || target.empty())
    return false;
  for (char c : name)
    if (!IsIdentChar(c))
      return false;
  return true;
}

void TryExtractApiVersion(const std::string &stmt, int &apiVersion) {
  const auto pos = stmt.find("kApiVersion");
  if (pos == std::string::npos)
    return;
  if (pos > 0 && IsIdentChar(stmt[pos - 1]))
    return;
  const size_t after = pos + 11;
  if (after < stmt.size() && IsIdentChar(stmt[after]))
    return;
  const auto eq = stmt.find('=', after);
  if (eq == std::string::npos)
    return;
  std::string rhs = Trim(stmt.substr(eq + 1));
  int val = 0;
  size_t digits = 0;
  while (digits < rhs.size() &&
         std::isdigit(static_cast<unsigned char>(rhs[digits]))) {
    val = val * 10 + (rhs[digits] - '0');
    ++digits;
  }
  if (digits > 0)
    apiVersion = val;
}

// Extracts the C++ type description from a `FieldType<...>` specialization.
std::string FormatFieldTypeArg(const std::string &specArgs) {
  const auto baseOf = specArgs.find("is_base_of_v<");
  if (baseOf != std::string::npos) {
    size_t start = baseOf + 13;
    size_t comma = specArgs.find(',', start);
    if (comma != std::string::npos)
      return "T (derived from " + Trim(specArgs.substr(start, comma - start)) + ")";
  }
  const auto comma = specArgs.find(',');
  return Trim(comma == std::string::npos ? specArgs : specArgs.substr(0, comma));
}

// Strips constructor member-initializer list (`: a_(a), b_(b)`) from a method
// signature once the parameter list `(...)` closes.
std::string CleanMethodSignature(const std::string &raw) {
  const std::string s = CollapseSpaces(raw);
  // Find the closing ')' of the parameter list. Skip leading `template <...>`
  // and `operator()` parentheses by tracking the last top-level `)` before any
  // single `:` or end-of-string.
  int parenDepth = 0;
  size_t lastTopCloseParen = std::string::npos;
  size_t ctorColon = std::string::npos;
  for (size_t i = 0; i < s.size(); ++i) {
    if (s[i] == '(') {
      ++parenDepth;
    } else if (s[i] == ')') {
      if (parenDepth > 0) {
        --parenDepth;
        if (parenDepth == 0)
          lastTopCloseParen = i;
      }
    } else if (s[i] == ':' && parenDepth == 0 &&
               lastTopCloseParen != std::string::npos) {
      const bool prevColon = (i > 0 && s[i - 1] == ':');
      const bool nextColon = (i + 1 < s.size() && s[i + 1] == ':');
      if (!prevColon && !nextColon) {
        ctorColon = i;
        break;
      }
    }
  }
  std::string out =
      ctorColon == std::string::npos ? s : Trim(s.substr(0, ctorColon));
  return out;
}

bool LooksLikeFunctionPointerField(const std::string &s) {
  // e.g. `bool (*valid)(void *, uint64_t) = nullptr`
  return s.find("(*") != std::string::npos;
}

bool IsPrecededByOperatorKeyword(const std::string &s, size_t idx) {
  size_t pos = idx;
  while (pos > 0) {
    const char ch = s[pos - 1];
    if (std::isspace(static_cast<unsigned char>(ch)) || ch == '<' ||
        ch == '>' || ch == '=' || ch == '-' || ch == '!' || ch == '+' ||
        ch == '*' || ch == '/' || ch == '%' || ch == '^' || ch == '&' ||
        ch == '|' || ch == '~') {
      --pos;
    } else {
      break;
    }
  }
  if (pos < 8)
    return false;
  if (s.compare(pos - 8, 8, "operator") != 0)
    return false;
  return pos == 8 || !IsIdentChar(s[pos - 9]);
}

bool LooksLikeMethod(const std::string &raw) {
  const std::string s = CollapseSpaces(raw);
  if (s.empty() || LooksLikeFunctionPointerField(s))
    return false;
  if (s.rfind("using ", 0) == 0 || s.rfind("typedef ", 0) == 0 ||
      s.rfind("friend ", 0) == 0 || s.rfind("static_assert", 0) == 0)
    return false;
  // Must have a parameter list `(...)` before any `=` outside parens and
  // template `<...>` arguments (except `operator=`).
  int angleDepth = 0;
  int parenDepth = 0;
  bool seenOpen = false;
  bool seenClose = false;
  for (size_t i = 0; i < s.size(); ++i) {
    const char c = s[i];
    if (parenDepth == 0) {
      if (c == '<' && !IsPrecededByOperatorKeyword(s, i)) {
        ++angleDepth;
        continue;
      }
      if (c == '>' && !(i > 0 && s[i - 1] == '-') &&
          !IsPrecededByOperatorKeyword(s, i) && angleDepth > 0) {
        --angleDepth;
        continue;
      }
    }
    if (angleDepth > 0)
      continue;
    if (c == '(') {
      ++parenDepth;
      seenOpen = true;
    } else if (c == ')') {
      if (parenDepth > 0) {
        --parenDepth;
        if (parenDepth == 0 && seenOpen)
          seenClose = true;
      }
    } else if (c == '=' && parenDepth == 0 && !seenClose) {
      if (IsPrecededByOperatorKeyword(s, i))
        continue;
      return false;
    }
  }
  return seenClose;
}

void ParseEnumItem(const std::string &rawItem, const std::string &doc,
                   EnumDoc &enumDoc) {
  const std::string item = CollapseSpaces(rawItem);
  if (item.empty())
    return;
  EnumValueDoc val;
  const auto eq = item.find('=');
  if (eq == std::string::npos) {
    val.name = item;
  } else {
    val.name = Trim(item.substr(0, eq));
    val.value = Trim(item.substr(eq + 1));
  }
  if (val.name.empty() || !IsIdentStart(val.name[0]))
    return;
  val.doc = doc;
  enumDoc.values.push_back(std::move(val));
}

void ParseHeader(const std::string &relPath, const std::string &source,
                 ParsedSdk &sdk) {
  HeaderDoc headerDoc;
  headerDoc.path = relPath;
  headerDoc.source = source;

  // Split into normalized lines.
  std::vector<std::string> lines;
  {
    std::istringstream ss(source);
    std::string line;
    while (std::getline(ss, line)) {
      if (!line.empty() && line.back() == '\r')
        line.pop_back();
      lines.push_back(std::move(line));
    }
  }

  enum class BlockKind {
    Namespace,
    Class,
    Enum,
    FieldTypeSpec,
    FunctionBody,
    Ignored
  };
  enum class Access { Public, Protected, Private };

  struct BlockFrame {
    BlockKind kind = BlockKind::Ignored;
    std::string nsName;
    Access access = Access::Private;
    bool isNestedEnum = false;
    TypeDoc typeDoc;
    EnumDoc enumDoc;
    std::string fieldTypeCpp;
    std::string fieldTypeInspector;
  };

  std::vector<BlockFrame> stack;
  std::vector<std::string> nsStack;
  std::vector<bool> scriptBuildPpStack;
  auto inScriptBuild = [&]() {
    for (bool b : scriptBuildPpStack)
      if (b)
        return true;
    return false;
  };

  std::vector<std::string> summaryLines;
  bool collectingSummary = true;
  std::vector<std::string> pendingComments;
  bool inBlockComment = false;

  std::string stmt;
  std::string stmtDoc;
  int parenDepth = 0;

  // Enum item accumulator when top of stack is BlockKind::Enum.
  std::string enumItemBuf;
  std::string enumItemLeadDoc;

  auto clearStmt = [&]() {
    stmt.clear();
    stmtDoc.clear();
    parenDepth = 0;
  };

  auto currentBlock = [&]() -> BlockFrame * {
    return stack.empty() ? nullptr : &stack.back();
  };

  auto insideIgnoredOrBody = [&]() -> bool {
    for (const auto &f : stack)
      if (f.kind == BlockKind::FunctionBody || f.kind == BlockKind::Ignored)
        return true;
    return false;
  };

  auto flushEnumItem = [&](const std::string &trailingComment) {
    auto *blk = currentBlock();
    if (!blk || blk->kind != BlockKind::Enum)
      return;
    const std::string trimmed = Trim(enumItemBuf);
    if (!trimmed.empty()) {
      std::string doc = enumItemLeadDoc;
      if (!trailingComment.empty()) {
        if (!doc.empty())
          doc += " — ";
        doc += trailingComment;
      }
      ParseEnumItem(trimmed, doc, blk->enumDoc);
    }
    enumItemBuf.clear();
    enumItemLeadDoc.clear();
  };

  auto recordFieldOrMethod = [&](BlockFrame &cls, const std::string &rawDecl,
                                 const std::string &doc, bool hasInlineBody) {
    if (cls.access != Access::Public)
      return;
    const std::string collapsed = CollapseSpaces(rawDecl);
    if (collapsed.empty())
      return;
    if (LooksLikeMethod(collapsed)) {
      if (collapsed.find("= delete") != std::string::npos)
        return;
      std::string sig = CleanMethodSignature(collapsed);
      if (!sig.empty())
        cls.typeDoc.methods.push_back({std::move(sig), doc});
      // Detect std::vector<T> Inspector list support dynamically from
      // ScriptProperties::Field.
      if (cls.typeDoc.name == "ScriptProperties" &&
          collapsed.find("std::vector<") != std::string::npos) {
        const bool already = std::any_of(
            sdk.inspectorFieldTypes.begin(), sdk.inspectorFieldTypes.end(),
            [](const InspectorFieldTypeDoc &d) {
              return d.inspectorType == "List";
            });
        if (!already)
          sdk.inspectorFieldTypes.push_back(
              {"std::vector<T>", "List", relPath});
      }
    } else if (!hasInlineBody) {
      if (collapsed.rfind("friend ", 0) == 0 ||
          collapsed.rfind("static_assert", 0) == 0)
        return;
      cls.typeDoc.fields.push_back({collapsed, doc});
    }
  };

  for (size_t li = 0; li < lines.size(); ++li) {
    std::string rawLine = lines[li];
    const std::string trimmedRaw = Trim(rawLine);

    // Preprocessor directives (may span multiple lines with trailing '\').
    if (!inBlockComment && !trimmedRaw.empty() && trimmedRaw[0] == '#') {
      std::string fullDirective = trimmedRaw;
      while (!fullDirective.empty() && fullDirective.back() == '\\' &&
             li + 1 < lines.size()) {
        fullDirective.pop_back();
        ++li;
        fullDirective += " " + Trim(lines[li]);
      }
      const std::string d = CollapseSpaces(fullDirective);
      if (d == "#pragma once" || d.rfind("#pragma ", 0) == 0) {
        continue;
      }
      collectingSummary = false;
      if (d.rfind("#define ", 0) == 0) {
        std::string rest = Trim(d.substr(8));
        size_t pos = 0;
        while (pos < rest.size() && IsIdentChar(rest[pos]))
          ++pos;
        const std::string mName = rest.substr(0, pos);
        std::string mSig = mName;
        if (pos < rest.size() && rest[pos] == '(') {
          const auto close = rest.find(')', pos);
          if (close != std::string::npos)
            mSig = rest.substr(0, close + 1);
        }
        const bool isIncludeGuard =
            mName.size() > 2 &&
            ((mName.size() >= 4 && mName.substr(mName.size() - 4) == "_HPP") ||
             (mName.size() >= 2 && mName.substr(mName.size() - 2) == "_H"));
        if (!mName.empty() && !isIncludeGuard) {
          sdk.macros.push_back(
              {mName, mSig, relPath, JoinComment(pendingComments)});
        }
        pendingComments.clear();
      } else if (d.rfind("#ifdef ", 0) == 0 || d.rfind("#if ", 0) == 0 ||
                 d.rfind("#ifndef ", 0) == 0) {
        const bool isSb = d.rfind("#ifndef ", 0) != 0 &&
                          d.find("ILMEEE_SCRIPT_BUILD") != std::string::npos;
        scriptBuildPpStack.push_back(isSb);
        pendingComments.clear();
      } else if (d.rfind("#else", 0) == 0 || d.rfind("#elif ", 0) == 0) {
        if (!scriptBuildPpStack.empty()) {
          scriptBuildPpStack.back() =
              (d.rfind("#elif ", 0) == 0 &&
               d.find("ILMEEE_SCRIPT_BUILD") != std::string::npos);
        }
        pendingComments.clear();
      } else if (d.rfind("#endif", 0) == 0) {
        if (!scriptBuildPpStack.empty())
          scriptBuildPpStack.pop_back();
        pendingComments.clear();
      } else {
        pendingComments.clear();
      }
      continue;
    }

    std::string code, trailingComment;
    StripLineComments(rawLine, code, trailingComment, inBlockComment);
    const std::string trimmedCode = Trim(code);

    // Pure blank line
    if (trimmedCode.empty() && trailingComment.empty()) {
      if (collectingSummary && !summaryLines.empty())
        collectingSummary = false;
      pendingComments.clear();
      continue;
    }

    // Pure comment line
    if (trimmedCode.empty() && !trailingComment.empty()) {
      if (collectingSummary)
        summaryLines.push_back(trailingComment);
      if (!insideIgnoredOrBody())
        pendingComments.push_back(trailingComment);
      continue;
    }

    collectingSummary = false;

    // Inside FieldType<...> specialization: capture `ScriptValueType::<Name>`.
    if (auto *blk = currentBlock();
        blk && blk->kind == BlockKind::FieldTypeSpec) {
      const auto svPos = trimmedCode.find("ScriptValueType::");
      if (svPos != std::string::npos) {
        size_t p = svPos + 17;
        size_t e = p;
        while (e < trimmedCode.size() && IsIdentChar(trimmedCode[e]))
          ++e;
        blk->fieldTypeInspector = trimmedCode.substr(p, e - p);
      }
    }

    // Check for access specifiers / ILMEEE_SCRIPTABLE_OBJECT inside a Class body.
    if (!insideIgnoredOrBody() && currentBlock() &&
        currentBlock()->kind == BlockKind::Class && stmt.empty()) {
      if (trimmedCode == "public:") {
        currentBlock()->access = Access::Public;
        pendingComments.clear();
        continue;
      }
      if (trimmedCode == "protected:") {
        currentBlock()->access = Access::Protected;
        pendingComments.clear();
        continue;
      }
      if (trimmedCode == "private:") {
        currentBlock()->access = Access::Private;
        pendingComments.clear();
        continue;
      }
      if (trimmedCode.rfind("ILMEEE_SCRIPTABLE_OBJECT(", 0) == 0) {
        currentBlock()->access = Access::Private;
        pendingComments.clear();
        continue;
      }
    }

    // Scan characters of `code` (comments already stripped; string/char literals
    // still present so respect quotes while scanning braces/parens/semicolons).
    bool inStr = false, inChr = false, esc = false;
    for (size_t ci = 0; ci < code.size(); ++ci) {
      const char ch = code[ci];
      if (inStr) {
        if (!insideIgnoredOrBody())
          stmt.push_back(ch);
        if (esc)
          esc = false;
        else if (ch == '\\')
          esc = true;
        else if (ch == '"')
          inStr = false;
        continue;
      }
      if (inChr) {
        if (!insideIgnoredOrBody())
          stmt.push_back(ch);
        if (esc)
          esc = false;
        else if (ch == '\\')
          esc = true;
        else if (ch == '\'')
          inChr = false;
        continue;
      }
      if (ch == '"') {
        inStr = true;
        if (!insideIgnoredOrBody())
          stmt.push_back(ch);
        continue;
      }
      if (ch == '\'') {
        inChr = true;
        if (!insideIgnoredOrBody())
          stmt.push_back(ch);
        continue;
      }

      // If inside FunctionBody or Ignored block, only balance braces.
      if (insideIgnoredOrBody()) {
        if (ch == '{') {
          BlockFrame f;
          f.kind = BlockKind::Ignored;
          stack.push_back(std::move(f));
        } else if (ch == '}') {
          if (!stack.empty())
            stack.pop_back();
          if (!insideIgnoredOrBody())
            pendingComments.clear();
        }
        continue;
      }

      // Inside Enum body: split items on ',' and finish on '}'.
      if (currentBlock() && currentBlock()->kind == BlockKind::Enum) {
        if (ch == ',') {
          flushEnumItem(trailingComment);
          trailingComment.clear();
          pendingComments.clear();
        } else if (ch == '}') {
          flushEnumItem(trailingComment);
          trailingComment.clear();
          EnumDoc finished = std::move(stack.back().enumDoc);
          const bool nested = stack.back().isNestedEnum;
          stack.pop_back();
          if (nested && currentBlock() &&
              currentBlock()->kind == BlockKind::Class) {
            currentBlock()->typeDoc.nestedEnums.push_back(std::move(finished));
          } else if (!InDetailNamespace(nsStack)) {
            sdk.enums.push_back(std::move(finished));
          }
          clearStmt();
          pendingComments.clear();
        } else {
          if (enumItemBuf.empty() && !std::isspace(static_cast<unsigned char>(ch))) {
            if (!pendingComments.empty()) {
              enumItemLeadDoc = JoinComment(pendingComments);
              pendingComments.clear();
            }
          }
          enumItemBuf.push_back(ch);
        }
        continue;
      }

      // Inside FieldTypeSpec block: wait for closing '}'.
      if (currentBlock() && currentBlock()->kind == BlockKind::FieldTypeSpec) {
        if (ch == '{') {
          BlockFrame f;
          f.kind = BlockKind::Ignored;
          stack.push_back(std::move(f));
        } else if (ch == '}') {
          const auto cpp = stack.back().fieldTypeCpp;
          const auto insp = stack.back().fieldTypeInspector;
          stack.pop_back();
          if (!cpp.empty() && !insp.empty())
            sdk.inspectorFieldTypes.push_back({cpp, insp, relPath});
          clearStmt();
          pendingComments.clear();
        }
        continue;
      }

      // Normal code at Global / Namespace / Class scope.
      if (ch == '(') {
        if (stmt.empty() && !pendingComments.empty()) {
          stmtDoc = JoinComment(pendingComments);
          pendingComments.clear();
        }
        ++parenDepth;
        stmt.push_back(ch);
        continue;
      }
      if (ch == ')') {
        if (parenDepth > 0)
          --parenDepth;
        stmt.push_back(ch);
        continue;
      }

      if (ch == '{' && parenDepth == 0) {
        const std::string cur = Trim(stmt);
        const bool inClass =
            currentBlock() && currentBlock()->kind == BlockKind::Class;

        if (!inClass) {
          std::string nsName;
          std::string enumName;
          ParsedTypeHeader typeHdr;
          if (ParseNamespaceDecl(cur, nsName)) {
            BlockFrame f;
            f.kind = BlockKind::Namespace;
            f.nsName = nsName;
            stack.push_back(std::move(f));
            nsStack.push_back(nsName);
            clearStmt();
            pendingComments.clear();
            continue;
          }
          if (ParseEnumDecl(cur, enumName)) {
            BlockFrame f;
            f.kind = BlockKind::Enum;
            f.isNestedEnum = false;
            f.enumDoc.name = enumName;
            f.enumDoc.qualifiedName = QualifyName(nsStack, enumName);
            f.enumDoc.header = relPath;
            f.enumDoc.doc = stmtDoc;
            stack.push_back(std::move(f));
            enumItemBuf.clear();
            enumItemLeadDoc.clear();
            clearStmt();
            pendingComments.clear();
            continue;
          }
          if (ParseTypeDecl(cur, typeHdr)) {
            if (typeHdr.isSpecialization) {
              if (typeHdr.name == "FieldType") {
                BlockFrame f;
                f.kind = BlockKind::FieldTypeSpec;
                f.fieldTypeCpp = FormatFieldTypeArg(typeHdr.specializationArgs);
                stack.push_back(std::move(f));
              } else {
                BlockFrame f;
                f.kind = BlockKind::Ignored;
                stack.push_back(std::move(f));
              }
            } else if (InDetailNamespace(nsStack)) {
              BlockFrame f;
              f.kind = BlockKind::Ignored;
              stack.push_back(std::move(f));
            } else {
              BlockFrame f;
              f.kind = BlockKind::Class;
              f.access = (typeHdr.kind == "struct") ? Access::Public
                                                    : Access::Private;
              f.typeDoc.name = typeHdr.name;
              f.typeDoc.qualifiedName = QualifyName(nsStack, typeHdr.name);
              f.typeDoc.kind = typeHdr.kind;
              f.typeDoc.header = relPath;
              f.typeDoc.templateHeader = typeHdr.templateHeader;
              f.typeDoc.bases = std::move(typeHdr.bases);
              f.typeDoc.doc = stmtDoc;
              stack.push_back(std::move(f));
            }
            clearStmt();
            pendingComments.clear();
            continue;
          }
          // Free function / concept / aggregate variable initializer at namespace
          // scope: ignore its brace body.
          BlockFrame f;
          f.kind = BlockKind::Ignored;
          stack.push_back(std::move(f));
          clearStmt();
          pendingComments.clear();
          continue;
        }

        // Inside a Class body:
        std::string enumName;
        ParsedTypeHeader nestedType;
        if (currentBlock()->access == Access::Public &&
            ParseEnumDecl(cur, enumName)) {
          BlockFrame f;
          f.kind = BlockKind::Enum;
          f.isNestedEnum = true;
          f.enumDoc.name = enumName;
          f.enumDoc.qualifiedName =
              currentBlock()->typeDoc.qualifiedName + "::" + enumName;
          f.enumDoc.header = relPath;
          f.enumDoc.doc = stmtDoc;
          stack.push_back(std::move(f));
          enumItemBuf.clear();
          enumItemLeadDoc.clear();
          clearStmt();
          pendingComments.clear();
          continue;
        }
        if (ParseTypeDecl(cur, nestedType)) {
          // Skip nested helper structs/classes (e.g. Coroutine::promise_type).
          BlockFrame f;
          f.kind = BlockKind::Ignored;
          stack.push_back(std::move(f));
          clearStmt();
          pendingComments.clear();
          continue;
        }
        if (LooksLikeMethod(cur)) {
          recordFieldOrMethod(*currentBlock(), cur, stmtDoc, true);
          BlockFrame f;
          f.kind = BlockKind::FunctionBody;
          stack.push_back(std::move(f));
          clearStmt();
          pendingComments.clear();
          continue;
        }
        // Brace-initialized field inside class body, e.g. `Vec3 scale{1, 1, 1};`
        // Keep the brace initializer inline in `stmt` until matching '}' and ';'.
        int innerBrace = 1;
        stmt.push_back('{');
        while (ci + 1 < code.size() && innerBrace > 0) {
          ++ci;
          const char c2 = code[ci];
          stmt.push_back(c2);
          if (c2 == '{')
            ++innerBrace;
          else if (c2 == '}')
            --innerBrace;
        }
        continue;
      }

      if (ch == '}' && parenDepth == 0) {
        if (!stack.empty()) {
          BlockFrame popped = std::move(stack.back());
          stack.pop_back();
          if (popped.kind == BlockKind::Namespace) {
            if (!nsStack.empty())
              nsStack.pop_back();
          } else if (popped.kind == BlockKind::Class) {
            // Skip empty trait primary templates (e.g. `template <class T>
            // struct FieldType {};`) while keeping real classes/structs.
            const bool emptyTrait = !popped.typeDoc.templateHeader.empty() &&
                                    popped.typeDoc.fields.empty() &&
                                    popped.typeDoc.methods.empty() &&
                                    popped.typeDoc.nestedEnums.empty() &&
                                    popped.typeDoc.bases.empty();
            if (!emptyTrait)
              sdk.types.push_back(std::move(popped.typeDoc));
          }
        }
        clearStmt();
        pendingComments.clear();
        continue;
      }

      if (ch == ';' && parenDepth == 0) {
        const std::string cur = Trim(stmt);
        std::string combinedDoc = stmtDoc;
        if (!trailingComment.empty()) {
          if (!combinedDoc.empty())
            combinedDoc += "\n";
          combinedDoc += trailingComment;
          trailingComment.clear();
        }
        if (currentBlock() && currentBlock()->kind == BlockKind::Class) {
          if (!cur.empty())
            recordFieldOrMethod(*currentBlock(), cur, combinedDoc, false);
        } else if (!cur.empty() && !InDetailNamespace(nsStack)) {
          TryExtractApiVersion(cur, sdk.apiVersion);
          std::string tmpl, aliasName, aliasTarget;
          if (ParseUsingAlias(cur, tmpl, aliasName, aliasTarget)) {
            sdk.aliases.push_back({aliasName, aliasTarget, tmpl, relPath,
                                   combinedDoc, inScriptBuild()});
          }
        }
        clearStmt();
        pendingComments.clear();
        continue;
      }

      // Accumulate normal statement characters.
      if (stmt.empty() && !std::isspace(static_cast<unsigned char>(ch))) {
        if (!pendingComments.empty()) {
          stmtDoc = JoinComment(pendingComments);
          pendingComments.clear();
        }
      }
      if (!stmt.empty() || !std::isspace(static_cast<unsigned char>(ch)))
        stmt.push_back(ch);
    }

    // Separate lines inside multi-line statements with a space so tokens don't
    // fuse across newlines (e.g. return type on line 1, name on line 2).
    if (!stmt.empty() && !std::isspace(static_cast<unsigned char>(stmt.back())))
      stmt.push_back(' ');
    if (currentBlock() && currentBlock()->kind == BlockKind::Enum &&
        !enumItemBuf.empty() && !trailingComment.empty()) {
      // Enum item without trailing comma on this line (last item before '}')
      flushEnumItem(trailingComment);
    }
  }

  headerDoc.summary = JoinComment(summaryLines);
  sdk.headers.push_back(std::move(headerDoc));
}

bool LoadAndParseSdk(const fs::path &sdkInclude, ParsedSdk &sdk,
                     std::string &error) {
  error.clear();
  if (sdkInclude.empty()) {
    error = "Script SDK include directory could not be resolved";
    return false;
  }
  const auto headers = DiscoverScriptSdkHeaders(sdkInclude);
  if (headers.empty()) {
    error = "No script SDK headers found under " + sdkInclude.string();
    return false;
  }
  for (const auto &rel : headers) {
    std::string source, readErr;
    if (!ReadTextFile(sdkInclude / rel, source, readErr)) {
      error = readErr;
      return false;
    }
    ParseHeader(rel, source, sdk);
  }
  return true;
}

json EnumToJson(const EnumDoc &e, bool summaryOnly) {
  json out = {{"name", e.name},
              {"qualifiedName", e.qualifiedName},
              {"header", e.header}};
  if (!e.doc.empty())
    out["doc"] = summaryOnly ? FirstLine(e.doc) : e.doc;
  if (summaryOnly) {
    out["valueCount"] = e.values.size();
  } else {
    json vals = json::array();
    for (const auto &v : e.values) {
      json item = {{"name", v.name}};
      if (!v.value.empty())
        item["value"] = v.value;
      if (!v.doc.empty())
        item["doc"] = v.doc;
      vals.push_back(std::move(item));
    }
    out["values"] = std::move(vals);
  }
  return out;
}

json TypeToJson(const TypeDoc &t, bool summaryOnly,
                const std::string &queryLower = {}) {
  json out = {{"name", t.name},
              {"qualifiedName", t.qualifiedName},
              {"kind", t.kind},
              {"header", t.header}};
  if (!t.templateHeader.empty())
    out["template"] = t.templateHeader;
  if (!t.bases.empty())
    out["bases"] = t.bases;
  if (!t.doc.empty())
    out["doc"] = summaryOnly ? FirstLine(t.doc) : t.doc;

  if (summaryOnly) {
    out["fieldCount"] = t.fields.size();
    out["methodCount"] = t.methods.size();
    if (!t.nestedEnums.empty()) {
      json names = json::array();
      for (const auto &ne : t.nestedEnums)
        names.push_back(ne.name);
      out["nestedEnums"] = std::move(names);
    }
    return out;
  }

  const bool typeHeaderMatches =
      queryLower.empty() || ContainsICase(t.name, queryLower) ||
      ContainsICase(t.qualifiedName, queryLower) ||
      ContainsICase(t.doc, queryLower);

  json fields = json::array();
  for (const auto &f : t.fields) {
    if (!typeHeaderMatches && !ContainsICase(f.text, queryLower) &&
        !ContainsICase(f.doc, queryLower))
      continue;
    json item = {{"declaration", f.text}};
    if (!f.doc.empty())
      item["doc"] = f.doc;
    fields.push_back(std::move(item));
  }
  if (!fields.empty())
    out["fields"] = std::move(fields);

  json methods = json::array();
  for (const auto &m : t.methods) {
    if (!typeHeaderMatches && !ContainsICase(m.text, queryLower) &&
        !ContainsICase(m.doc, queryLower))
      continue;
    json item = {{"signature", m.text}};
    if (!m.doc.empty())
      item["doc"] = m.doc;
    methods.push_back(std::move(item));
  }
  if (!methods.empty())
    out["methods"] = std::move(methods);

  json nestedEnums = json::array();
  for (const auto &ne : t.nestedEnums) {
    bool enumMatches = typeHeaderMatches || ContainsICase(ne.name, queryLower) ||
                       ContainsICase(ne.doc, queryLower);
    if (!enumMatches) {
      for (const auto &v : ne.values)
        if (ContainsICase(v.name, queryLower) || ContainsICase(v.doc, queryLower))
          enumMatches = true;
    }
    if (enumMatches)
      nestedEnums.push_back(EnumToJson(ne, false));
  }
  if (!nestedEnums.empty())
    out["nestedEnums"] = std::move(nestedEnums);

  return out;
}

bool HeaderMatchesFilter(const std::string &headerPath,
                         const std::string &filterLower) {
  if (filterLower.empty())
    return true;
  const std::string pathLower = Lowercase(headerPath);
  if (pathLower == filterLower)
    return true;
  const std::string fileLower =
      Lowercase(fs::path(headerPath).filename().string());
  if (fileLower == filterLower)
    return true;
  return pathLower.find(filterLower) != std::string::npos;
}

bool SymbolMatches(const std::string &name, const std::string &qualified,
                   const std::string &symbolLower) {
  if (symbolLower.empty())
    return true;
  return Lowercase(name) == symbolLower || Lowercase(qualified) == symbolLower;
}

bool TypeMatchesQuery(const TypeDoc &t, const std::string &queryLower) {
  if (queryLower.empty())
    return true;
  if (ContainsICase(t.name, queryLower) ||
      ContainsICase(t.qualifiedName, queryLower) ||
      ContainsICase(t.doc, queryLower))
    return true;
  for (const auto &b : t.bases)
    if (ContainsICase(b, queryLower))
      return true;
  for (const auto &f : t.fields)
    if (ContainsICase(f.text, queryLower) || ContainsICase(f.doc, queryLower))
      return true;
  for (const auto &m : t.methods)
    if (ContainsICase(m.text, queryLower) || ContainsICase(m.doc, queryLower))
      return true;
  for (const auto &ne : t.nestedEnums) {
    if (ContainsICase(ne.name, queryLower) || ContainsICase(ne.doc, queryLower))
      return true;
    for (const auto &v : ne.values)
      if (ContainsICase(v.name, queryLower) || ContainsICase(v.doc, queryLower))
        return true;
  }
  return false;
}

bool EnumMatchesQuery(const EnumDoc &e, const std::string &queryLower) {
  if (queryLower.empty())
    return true;
  if (ContainsICase(e.name, queryLower) ||
      ContainsICase(e.qualifiedName, queryLower) ||
      ContainsICase(e.doc, queryLower))
    return true;
  for (const auto &v : e.values)
    if (ContainsICase(v.name, queryLower) || ContainsICase(v.doc, queryLower))
      return true;
  return false;
}

} // namespace

std::vector<std::string>
DiscoverScriptSdkHeaders(const fs::path &sdkInclude) {
  std::vector<std::string> result;
  if (sdkInclude.empty())
    return result;
  std::error_code ec;
  const fs::path root = fs::weakly_canonical(sdkInclude, ec);
  const fs::path base = ec ? sdkInclude : root;

  auto addIfRegular = [&](const fs::path &file) {
    std::error_code fec;
    if (fs::is_symlink(file, fec) || !fs::is_regular_file(file, fec))
      return;
    const std::string rel = file.lexically_relative(base).generic_string();
    if (rel.empty() || rel.rfind("..", 0) == 0)
      return;
    if (std::find(result.begin(), result.end(), rel) == result.end())
      result.push_back(rel);
  };

  // Core entry headers (same set hashed by ComputeSdkSignature in NativeScripts.cpp).
  addIfRegular(base / "core_engine/core/Component.hpp");
  addIfRegular(base / "core_engine/NativeScriptTypes.hpp");

  // All headers under core_engine/script/ discovered automatically.
  std::vector<fs::path> scriptFiles;
  const fs::path scriptDir = base / "core_engine/script";
  for (fs::recursive_directory_iterator it(
           scriptDir, fs::directory_options::skip_permission_denied, ec),
       end;
       !ec && it != end; it.increment(ec)) {
    std::error_code fec;
    if (it->is_symlink(fec) || !it->is_regular_file(fec))
      continue;
    const std::string ext = Lowercase(it->path().extension().string());
    if (ext == ".hpp" || ext == ".h")
      scriptFiles.push_back(it->path());
  }
  std::sort(scriptFiles.begin(), scriptFiles.end());
  for (const auto &f : scriptFiles)
    addIfRegular(f);

  return result;
}

json HandleScriptingApiTool(const json &args, const fs::path &sdkInclude,
                            const std::vector<std::string> &movementScripts) {
  if (!args.is_object())
    return {{"error", "Arguments must be an object"}};

  for (const auto &[key, _] : args.items()) {
    if (key != "symbol" && key != "header" && key != "query" &&
        key != "summaryOnly" && key != "includeSource")
      return {{"error", "Unknown argument '" + key + "'"}};
  }

  std::string symbol, header, query;
  bool summaryOnly = false;
  bool includeSource = false;

  auto optStr = [&](const char *k, std::string &out) -> bool {
    auto it = args.find(k);
    if (it == args.end())
      return true;
    if (!it->is_string())
      return false;
    out = it->get<std::string>();
    return true;
  };
  auto optBool = [&](const char *k, bool &out) -> bool {
    auto it = args.find(k);
    if (it == args.end())
      return true;
    if (!it->is_boolean())
      return false;
    out = it->get<bool>();
    return true;
  };

  if (!optStr("symbol", symbol) || !optStr("header", header) ||
      !optStr("query", query) || !optBool("summaryOnly", summaryOnly) ||
      !optBool("includeSource", includeSource))
    return {{"error", "Invalid argument type"}};

  ParsedSdk sdk;
  std::string err;
  if (!LoadAndParseSdk(sdkInclude, sdk, err))
    return {{"error", err}};

  const std::string symbolLower = Lowercase(Trim(symbol));
  const std::string headerLower = Lowercase(Trim(header));
  const std::string queryLower = Lowercase(Trim(query));

  // If `symbol` matches an alias (e.g. `AudioGameObject` ->
  // `ilmeee::script::AudioGameObject`), also match its target type.
  std::string resolvedAliasTargetLower;
  if (!symbolLower.empty()) {
    for (const auto &a : sdk.aliases) {
      if (Lowercase(a.name) == symbolLower) {
        std::string target = a.target;
        const auto angle = target.find('<');
        if (angle != std::string::npos)
          target = target.substr(0, angle);
        resolvedAliasTargetLower = Lowercase(Trim(target));
        break;
      }
    }
  }

  auto matchesSymbol = [&](const std::string &name,
                           const std::string &qualified) -> bool {
    if (symbolLower.empty())
      return true;
    if (SymbolMatches(name, qualified, symbolLower))
      return true;
    if (!resolvedAliasTargetLower.empty() &&
        SymbolMatches(name, qualified, resolvedAliasTargetLower))
      return true;
    return false;
  };

  std::set<std::string> matchedHeaders;

  json typesJson = json::array();
  for (const auto &t : sdk.types) {
    if (!HeaderMatchesFilter(t.header, headerLower))
      continue;
    if (!matchesSymbol(t.name, t.qualifiedName))
      continue;
    if (!TypeMatchesQuery(t, queryLower))
      continue;
    typesJson.push_back(TypeToJson(t, summaryOnly, queryLower));
    matchedHeaders.insert(t.header);
  }

  json enumsJson = json::array();
  for (const auto &e : sdk.enums) {
    if (!HeaderMatchesFilter(e.header, headerLower))
      continue;
    if (!matchesSymbol(e.name, e.qualifiedName))
      continue;
    if (!EnumMatchesQuery(e, queryLower))
      continue;
    enumsJson.push_back(EnumToJson(e, summaryOnly));
    matchedHeaders.insert(e.header);
  }

  json macrosJson = json::array();
  for (const auto &m : sdk.macros) {
    if (!HeaderMatchesFilter(m.header, headerLower))
      continue;
    if (!symbolLower.empty() && Lowercase(m.name) != symbolLower)
      continue;
    if (!queryLower.empty() && !ContainsICase(m.name, queryLower) &&
        !ContainsICase(m.signature, queryLower) &&
        !ContainsICase(m.doc, queryLower))
      continue;
    json item = {{"name", m.name}, {"signature", m.signature}, {"header", m.header}};
    if (!m.doc.empty())
      item["doc"] = summaryOnly ? FirstLine(m.doc) : m.doc;
    macrosJson.push_back(std::move(item));
    matchedHeaders.insert(m.header);
  }

  json aliasesJson = json::array();
  for (const auto &a : sdk.aliases) {
    if (!HeaderMatchesFilter(a.header, headerLower))
      continue;
    if (!symbolLower.empty() && Lowercase(a.name) != symbolLower &&
        Lowercase(a.target) != symbolLower)
      continue;
    if (!queryLower.empty() && !ContainsICase(a.name, queryLower) &&
        !ContainsICase(a.target, queryLower) &&
        !ContainsICase(a.doc, queryLower))
      continue;
    json item = {{"name", a.name},
                 {"target", a.target},
                 {"header", a.header},
                 {"scriptBuildOnly", a.scriptBuildOnly}};
    if (!a.templateHeader.empty())
      item["template"] = a.templateHeader;
    if (!a.doc.empty())
      item["doc"] = summaryOnly ? FirstLine(a.doc) : a.doc;
    aliasesJson.push_back(std::move(item));
    matchedHeaders.insert(a.header);
  }

  json fieldTypesJson = json::array();
  for (const auto &ft : sdk.inspectorFieldTypes) {
    if (!HeaderMatchesFilter(ft.header, headerLower))
      continue;
    if (!queryLower.empty() && !ContainsICase(ft.cppType, queryLower) &&
        !ContainsICase(ft.inspectorType, queryLower))
      continue;
    fieldTypesJson.push_back({{"cppType", ft.cppType},
                              {"inspectorType", ft.inspectorType},
                              {"header", ft.header}});
  }

  const bool filtered =
      !symbolLower.empty() || !headerLower.empty() || !queryLower.empty();
  json headersJson = json::array();
  json sourcesJson = json::array();
  for (const auto &h : sdk.headers) {
    const bool keep =
        !filtered ? true
                  : (!headerLower.empty()
                         ? HeaderMatchesFilter(h.path, headerLower)
                         : (matchedHeaders.count(h.path) > 0 ||
                            (!queryLower.empty() &&
                             (ContainsICase(h.path, queryLower) ||
                              ContainsICase(h.summary, queryLower)))));
    if (!keep)
      continue;
    json item = {{"path", h.path}};
    if (!h.summary.empty())
      item["summary"] = summaryOnly ? FirstLine(h.summary) : h.summary;
    headersJson.push_back(std::move(item));
    if (includeSource)
      sourcesJson.push_back({{"path", h.path}, {"content", h.source}});
  }

  json out = {{"apiVersion", sdk.apiVersion},
              {"entryHeader", "core_engine/core/Component.hpp"},
              {"headerCount", sdk.headers.size()},
              {"headers", std::move(headersJson)},
              {"types", std::move(typesJson)},
              {"enums", std::move(enumsJson)},
              {"macros", std::move(macrosJson)},
              {"aliases", std::move(aliasesJson)}};
  if (!fieldTypesJson.empty() && symbolLower.empty())
    out["inspectorFieldTypes"] = std::move(fieldTypesJson);
  if (!movementScripts.empty() && !filtered)
    out["movementScripts"] = movementScripts;
  if (includeSource)
    out["sources"] = std::move(sourcesJson);
  return out;
}

json ListScriptingApiResources(const fs::path &sdkInclude) {
  json resources = json::array();
  resources.push_back(
      {{"uri", kUriOverview},
       {"name", "Ilmeee C++ Scripting API (Overview)"},
       {"description",
        "Auto-generated overview of all C++ scripting SDK headers, classes, "
        "enums, macros, short-name aliases, and Inspector field types."},
       {"mimeType", "application/json"}});
  resources.push_back(
      {{"uri", kUriFull},
       {"name", "Ilmeee C++ Scripting API (Full Reference)"},
       {"description",
        "Auto-generated full structured reference parsed directly from the "
        "engine's C++ scripting SDK headers."},
       {"mimeType", "application/json"}});

  for (const auto &rel : DiscoverScriptSdkHeaders(sdkInclude)) {
    std::string source, err;
    std::string desc = "Raw C++ scripting SDK header: " + rel;
    if (ReadTextFile(sdkInclude / rel, source, err)) {
      ParsedSdk single;
      ParseHeader(rel, source, single);
      if (!single.headers.empty() && !single.headers.front().summary.empty())
        desc = FirstLine(single.headers.front().summary);
    }
    resources.push_back({{"uri", std::string(kUriHeaderPrefix) + rel},
                         {"name", rel},
                         {"description", std::move(desc)},
                         {"mimeType", "text/x-c++hdr"}});
  }
  return resources;
}

json ReadScriptingApiResource(
    const std::string &uri, const fs::path &sdkInclude,
    const std::vector<std::string> &movementScripts) {
  if (uri == kUriOverview) {
    json doc = HandleScriptingApiTool({{"summaryOnly", true}}, sdkInclude,
                                      movementScripts);
    if (doc.contains("error"))
      return doc;
    return {{"uri", uri},
            {"mimeType", "application/json"},
            {"text", doc.dump(2)}};
  }
  if (uri == kUriFull) {
    json doc =
        HandleScriptingApiTool(json::object(), sdkInclude, movementScripts);
    if (doc.contains("error"))
      return doc;
    return {{"uri", uri},
            {"mimeType", "application/json"},
            {"text", doc.dump(2)}};
  }
  const std::string prefix(kUriHeaderPrefix);
  if (uri.rfind(prefix, 0) == 0) {
    const std::string wanted = uri.substr(prefix.size());
    // Strict allow-list against discovered SDK headers prevents path traversal.
    const auto headers = DiscoverScriptSdkHeaders(sdkInclude);
    if (std::find(headers.begin(), headers.end(), wanted) == headers.end())
      return {{"error", "Unknown scripting SDK header resource: " + uri}};
    std::string content, err;
    if (!ReadTextFile(sdkInclude / wanted, content, err))
      return {{"error", err}};
    return {{"uri", uri},
            {"mimeType", "text/x-c++hdr"},
            {"text", std::move(content)}};
  }
  return {{"error", "Resource not found: " + uri}};
}

} // namespace ilmeee
