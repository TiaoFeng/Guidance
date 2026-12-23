#include "markdown_math.h"
#include <QStringView>

namespace MarkdownMath {

QString placeholderToken(int index) {
  return QString(QChar(0xE100)) + QStringLiteral("G") + QString::number(index) +
         QChar(0xE101);
}

bool isEscapedAt(const QString &text, int index) {
  int slashes = 0;
  for (int i = index - 1; i >= 0 && text.at(i) == QLatin1Char('\\'); --i)
    ++slashes;
  return (slashes % 2) == 1;
}

// If an HTML tag or comment starts at start, return the index just past it;
// otherwise return start. Math inside tag attributes is not visible text.
int skipHtmlTagAt(const QString &text, int start, int end) {
  if (start >= end || text.at(start) != QLatin1Char('<'))
    return start;
  if (start + 3 < end && QStringView(text).mid(start, 4) == u"<!--") {
    const int close = text.indexOf(QLatin1String("-->"), start + 4);
    return close < 0 ? end : close + 3;
  }
  if (start + 1 >= end)
    return start;
  const QChar next = text.at(start + 1);
  if (!(next.isLetter() || next == QLatin1Char('/') ||
        next == QLatin1Char('!') || next == QLatin1Char('?')))
    return start;
  QChar quote;
  for (int i = start + 1; i < end; ++i) {
    const QChar c = text.at(i);
    if (c == QLatin1Char('\n'))
      return start;
    if (!quote.isNull()) {
      if (c == quote)
        quote = QChar();
      continue;
    }
    if (c == QLatin1Char('"') || c == QLatin1Char('\'')) {
      quote = c;
    } else if (c == QLatin1Char('>')) {
      return i + 1;
    }
  }
  return start;
}

// If an inline link/image destination starts at parenStart, return the index
// just past its closing parenthesis; otherwise return parenStart. Destinations
// and titles are not visible text and may legitimately contain '$'.
int skipLinkDestinationAt(const QString &text, int parenStart, int end) {
  if (parenStart >= end || text.at(parenStart) != QLatin1Char('('))
    return parenStart;
  int depth = 0;
  QChar quote;
  for (int i = parenStart; i < end; ++i) {
    const QChar c = text.at(i);
    if (c == QLatin1Char('\n'))
      return parenStart;
    if (!quote.isNull()) {
      if (c == quote)
        quote = QChar();
      continue;
    }
    if (c == QLatin1Char('\\') && i + 1 < end) {
      ++i;
      continue;
    }
    if (c == QLatin1Char('"') || c == QLatin1Char('\'')) {
      quote = c;
    } else if (c == QLatin1Char('(')) {
      ++depth;
    } else if (c == QLatin1Char(')')) {
      --depth;
      if (depth == 0)
        return i + 1;
    }
  }
  return parenStart;
}

bool isLinkReferenceDefinitionLine(const QString &text, int start, int end) {
  int p = start;
  int spaces = 0;
  while (p < end && spaces < 3 && text.at(p) == QLatin1Char(' ')) {
    ++p;
    ++spaces;
  }
  if (p >= end || text.at(p) != QLatin1Char('['))
    return false;
  for (int i = p + 1; i < end; ++i) {
    const QChar c = text.at(i);
    if (c == QLatin1Char('\\') && i + 1 < end) {
      ++i;
      continue;
    }
    if (c == QLatin1Char('['))
      return false;
    if (c == QLatin1Char(']'))
      return i + 1 < end && text.at(i + 1) == QLatin1Char(':');
  }
  return false;
}

QString stripOptionalCarriageReturn(QStringView line) {
  if (line.endsWith(QLatin1Char('\r')))
    line.chop(1);
  return line.toString();
}

struct FencePrefix {
  int afterQuote = 0;
  int content = 0;
  int quoteDepth = 0;
};

FencePrefix fencePrefix(const QString &line) {
  FencePrefix prefix;
  int pos = 0;
  while (true) {
    int spaces = 0;
    while (pos + spaces < line.size() && spaces < 3 &&
           line.at(pos + spaces) == QLatin1Char(' '))
      ++spaces;
    if (pos + spaces < line.size() && line.at(pos + spaces) == QLatin1Char('>')) {
      pos += spaces + 1;
      ++prefix.quoteDepth;
      if (pos < line.size() && line.at(pos) == QLatin1Char(' '))
        ++pos;
      continue;
    }
    break;
  }
  prefix.afterQuote = pos;
  prefix.content = pos;
  int spaces = 0;
  while (prefix.content < line.size() && spaces < 3 &&
         line.at(prefix.content) == QLatin1Char(' ')) {
    ++prefix.content;
    ++spaces;
  }
  return prefix;
}

struct FenceState {
  bool inFence = false;
  QChar marker;
  int length = 0;
  int quoteDepth = 0;
};

// Return true when a complete line at [start, end) is code and was copied
// verbatim (including its newline); *next receives the index after it.
bool copyCodeLine(const QString &markdown, int start, int end, FenceState *fence,
                  QString *out, int *next) {
  const QString line = stripOptionalCarriageReturn(
      QStringView(markdown).mid(start, end - start));
  const FencePrefix prefix = fencePrefix(line);
  if (fence->inFence) {
    if (prefix.quoteDepth < fence->quoteDepth) {
      fence->inFence = false;
    } else {
      if (prefix.content < line.size() &&
          line.at(prefix.content) == fence->marker) {
        int run = 0;
        while (prefix.content + run < line.size() &&
               line.at(prefix.content + run) == fence->marker)
          ++run;
        const QString rest = line.mid(prefix.content + run).trimmed();
        if (run >= fence->length && rest.isEmpty())
          fence->inFence = false;
      }
      *out += QStringView(markdown).mid(start, end - start);
      *out += QLatin1Char('\n');
      *next = end < markdown.size() ? end + 1 : end;
      return true;
    }
  }
  if (prefix.content < line.size() &&
      (line.at(prefix.content) == QLatin1Char('`') ||
       line.at(prefix.content) == QLatin1Char('~'))) {
    const QChar marker = line.at(prefix.content);
    int run = 0;
    while (prefix.content + run < line.size() &&
           line.at(prefix.content + run) == marker)
      ++run;
    if (run >= 3) {
      fence->inFence = true;
      fence->marker = marker;
      fence->length = run;
      fence->quoteDepth = prefix.quoteDepth;
      *out += QStringView(markdown).mid(start, end - start);
      *out += QLatin1Char('\n');
      *next = end < markdown.size() ? end + 1 : end;
      return true;
    }
  }
  const QStringView afterQuote = QStringView(line).mid(prefix.afterQuote);
  if (afterQuote.startsWith(QLatin1String("    ")) ||
      afterQuote.startsWith(QLatin1Char('\t'))) {
    *out += QStringView(markdown).mid(start, end - start);
    *out += QLatin1Char('\n');
    *next = end < markdown.size() ? end + 1 : end;
    return true;
  }
  return false;
}

// Replace math spans outside fenced/indented code and inline code with
// private-use placeholder tokens. The original source is never modified.
void extractMathSpans(const QString &markdown, QString *output,
                      QList<MathSpan> *spans, bool *limitReached) {
  *limitReached = false;
  QString out;
  out.reserve(markdown.size());
  int i = 0;
  const int n = markdown.size();
  qsizetype totalSourceChars = 0;
  qsizetype scanChars = 0;
  const qsizetype scanBudget =
      qMax<qsizetype>(512 * 1024, qsizetype(n) * 4);
  bool scanBudgetExceeded = false;
  auto chargeScan = [&](qsizetype amount) {
    scanChars += qMax<qsizetype>(1, amount);
    return scanChars <= scanBudget;
  };
  // Skip a fenced code block starting on the line at lineStart when scanning
  // for a closing math delimiter. Returns false when the line does not open a
  // fence; otherwise *after is the index just past the closing fence line.
  auto skipFencedBlockAt = [&](int lineStart, int *after) -> bool {
    int lineEnd = markdown.indexOf(QLatin1Char('\n'), lineStart);
    if (lineEnd < 0)
      lineEnd = n;
    const QString line = stripOptionalCarriageReturn(
        QStringView(markdown).mid(lineStart, lineEnd - lineStart));
    const FencePrefix prefix = fencePrefix(line);
    if (prefix.content >= line.size())
      return false;
    const QChar marker = line.at(prefix.content);
    if (marker != QLatin1Char('`') && marker != QLatin1Char('~'))
      return false;
    int run = 0;
    while (prefix.content + run < line.size() &&
           line.at(prefix.content + run) == marker)
      ++run;
    if (run < 3)
      return false;
    int pos = lineEnd < n ? lineEnd + 1 : n;
    if (!chargeScan((lineEnd - lineStart) + 1)) {
      scanBudgetExceeded = true;
      *after = n;
      return true;
    }
    while (pos < n) {
      int end = markdown.indexOf(QLatin1Char('\n'), pos);
      if (end < 0)
        end = n;
      const QString nextLine = stripOptionalCarriageReturn(
          QStringView(markdown).mid(pos, end - pos));
      const FencePrefix nextPrefix = fencePrefix(nextLine);
      if (!chargeScan((end - pos) + 1)) {
        scanBudgetExceeded = true;
        *after = n;
        return true;
      }
      if (nextPrefix.quoteDepth < prefix.quoteDepth) {
        *after = pos;
        return true;
      }
      const int next = end < n ? end + 1 : n;
      if (nextPrefix.content < nextLine.size() &&
          nextLine.at(nextPrefix.content) == marker) {
        int closeRun = 0;
        while (nextPrefix.content + closeRun < nextLine.size() &&
               nextLine.at(nextPrefix.content + closeRun) == marker)
          ++closeRun;
        const QString rest =
            nextLine.mid(nextPrefix.content + closeRun).trimmed();
        if (closeRun >= run && rest.isEmpty()) {
          *after = next;
          return true;
        }
      }
      pos = next;
    }
    *after = n;
    return true;
  };
  FenceState fence;
  int cachedLineEnd = -1;
  while (i < n) {
    if (!chargeScan(1)) {
      scanBudgetExceeded = true;
      break;
    }
    if (i == 0 || markdown.at(i - 1) == QLatin1Char('\n')) {
      int end = markdown.indexOf(QLatin1Char('\n'), i);
      if (end < 0)
        end = n;
      int next = i;
      if (copyCodeLine(markdown, i, end, &fence, &out, &next)) {
        i = next;
        continue;
      }
      if (isLinkReferenceDefinitionLine(markdown, i, end)) {
        out += QStringView(markdown).mid(i, end - i);
        if (end < n)
          out += QLatin1Char('\n');
        i = end < n ? end + 1 : n;
        continue;
      }
    }
    if (markdown.at(i) == QLatin1Char('<')) {
      const int after = skipHtmlTagAt(markdown, i, n);
      if (after > i) {
        out += QStringView(markdown).mid(i, after - i);
        i = after;
        continue;
      }
    }
    if (markdown.at(i) == QLatin1Char(']') && i + 1 < n &&
        markdown.at(i + 1) == QLatin1Char('(') &&
        !isEscapedAt(markdown, i)) {
      const int after = skipLinkDestinationAt(markdown, i + 1, n);
      if (after > i + 1) {
        out += QStringView(markdown).mid(i, after - i);
        i = after;
        continue;
      }
    }
    const QChar ch = markdown.at(i);
    if (ch == QLatin1Char('`')) {
      int run = 0;
      while (i + run < n && markdown.at(i + run) == QLatin1Char('`'))
        ++run;
      int search = i + run;
      int close = -1;
      while (search < n) {
        const int candidate = markdown.indexOf(QLatin1Char('`'), search);
        if (candidate < 0)
          break;
        int closeRun = 0;
        while (candidate + closeRun < n &&
               markdown.at(candidate + closeRun) == QLatin1Char('`'))
          ++closeRun;
        if (!chargeScan(candidate - search + closeRun)) {
          scanBudgetExceeded = true;
          break;
        }
        if (closeRun == run) {
          close = candidate + closeRun;
          break;
        }
        search = candidate + closeRun;
      }
      if (scanBudgetExceeded)
        break;
      if (close < 0) {
        out += QStringView(markdown).mid(i, run);
        i += run;
      } else {
        out += QStringView(markdown).mid(i, close - i);
        i = close;
      }
      continue;
    }
    if (ch == QLatin1Char('\\') && i + 1 < n &&
        (markdown.at(i + 1) == QLatin1Char('(') ||
         markdown.at(i + 1) == QLatin1Char('['))) {
      const bool display = markdown.at(i + 1) == QLatin1Char('[');
      if (spans->size() >= kMaxFormulas ||
          totalSourceChars >= kMaxTotalSourceChars) {
        *limitReached = true;
        out += QStringView(markdown).mid(i);
        i = n;
        break;
      }
      int scan = i + 2;
      int close = -1;
      if (!display) {
        int lineEnd = markdown.indexOf(QLatin1Char('\n'), scan);
        if (lineEnd < 0)
          lineEnd = n;
        while (scan < lineEnd) {
          if (markdown.at(scan) == QLatin1Char('\\') && scan + 1 < lineEnd &&
              markdown.at(scan + 1) == QLatin1Char(')') &&
              !isEscapedAt(markdown, scan)) {
            close = scan;
            break;
          }
          if (!chargeScan(1)) {
            scanBudgetExceeded = true;
            break;
          }
          ++scan;
        }
      } else {
        const QChar closeChar = QLatin1Char(']');
        while (scan < n) {
          if (!chargeScan(1)) {
            scanBudgetExceeded = true;
            break;
          }
          if (markdown.at(scan) == QLatin1Char('\\') && scan + 1 < n &&
              markdown.at(scan + 1) == closeChar &&
              !isEscapedAt(markdown, scan)) {
            close = scan;
            break;
          }
          ++scan;
        }
      }
      if (scanBudgetExceeded)
        break;
      if (close > i + 2) {
        int sourceStart = i + 2;
        int sourceEnd = close;
        while (sourceStart < sourceEnd &&
               markdown.at(sourceStart).isSpace())
          ++sourceStart;
        while (sourceEnd > sourceStart &&
               markdown.at(sourceEnd - 1).isSpace())
          --sourceEnd;
        const QString source =
            markdown.mid(sourceStart, sourceEnd - sourceStart);
        if (!source.isEmpty() && source.size() <= kMaxSourceLength) {
          if (totalSourceChars + source.size() > kMaxTotalSourceChars) {
            *limitReached = true;
            out += QStringView(markdown).mid(i);
            i = n;
            break;
          }
          MathSpan span;
          span.display = display;
          span.start = i;
          span.end = close + 2;
          span.sourceStart = sourceStart;
          span.sourceEnd = sourceEnd;
          span.source = source;
          span.placeholder = placeholderToken(spans->size());
          spans->append(span);
          totalSourceChars += source.size();
          out += span.placeholder;
          i = close + 2;
          continue;
        }
      }
      // Not a valid math span: keep the escaped delimiter as normal text.
      out += markdown.at(i);
      out += markdown.at(i + 1);
      i += 2;
      continue;
    }
    if (ch == QLatin1Char('\\') && i + 1 < n) {
      out += markdown.at(i);
      out += markdown.at(i + 1);
      i += 2;
      continue;
    }
    if (ch == QLatin1Char('!') && i + 1 < n &&
        markdown.at(i + 1) == QLatin1Char('[')) {
      // Image alt text is not rendered as visible inline content, so math
      // inside it must not become a pending preview formula.
      int j = i + 2;
      int depth = 1;
      while (j < n) {
        if (markdown.at(j) == QLatin1Char('\\') && j + 1 < n) {
          j += 2;
          continue;
        }
        if (markdown.at(j) == QLatin1Char('['))
          ++depth;
        else if (markdown.at(j) == QLatin1Char(']') && --depth == 0)
          break;
        ++j;
      }
      if (j < n && markdown.at(j) == QLatin1Char(']')) {
        // Stop before the closing bracket so the ](destination) handling below
        // still skips the image destination instead of scanning math in it.
        out += QStringView(markdown).mid(i, j - i);
        i = j;
        continue;
      }
    }
    if (ch == QLatin1Char('$')) {
      if (spans->size() >= kMaxFormulas ||
          totalSourceChars >= kMaxTotalSourceChars) {
        *limitReached = true;
        out += QStringView(markdown).mid(i);
        i = n;
        break;
      }
      if (i + 1 < n && markdown.at(i + 1) == QLatin1Char('$')) {
        int scan = i + 2;
        int close = -1;
        while (scan < n) {
          if (scan == 0 || markdown.at(scan - 1) == QLatin1Char('\n')) {
            int after = scan;
            if (skipFencedBlockAt(scan, &after)) {
              if (scanBudgetExceeded)
                break;
              scan = after > scan ? after : scan + 1;
              continue;
            }
          }
          const QChar scanChar = markdown.at(scan);
          if (scanChar == QLatin1Char('`')) {
            int run = 0;
            while (scan + run < n &&
                   markdown.at(scan + run) == QLatin1Char('`'))
              ++run;
            int search = scan + run;
            int afterCode = -1;
            while (search < n) {
              const int candidate = markdown.indexOf(QLatin1Char('`'), search);
              if (candidate < 0)
                break;
              int closeRun = 0;
              while (candidate + closeRun < n &&
                     markdown.at(candidate + closeRun) == QLatin1Char('`'))
                ++closeRun;
              if (!chargeScan(candidate - search + closeRun)) {
                scanBudgetExceeded = true;
                break;
              }
              if (closeRun == run) {
                afterCode = candidate + closeRun;
                break;
              }
              search = candidate + closeRun;
            }
            if (scanBudgetExceeded)
              break;
            scan = afterCode >= 0 ? afterCode : scan + run;
            continue;
          }
          if (!chargeScan(1)) {
            scanBudgetExceeded = true;
            break;
          }
          if (scanChar == QLatin1Char('$') && scan + 1 < n &&
              markdown.at(scan + 1) == QLatin1Char('$') &&
              !isEscapedAt(markdown, scan)) {
            close = scan;
            break;
          }
          ++scan;
        }
        if (scanBudgetExceeded)
          break;
        if (close > i + 2) {
          const QString source = markdown.mid(i + 2, close - (i + 2)).trimmed();
          if (!source.isEmpty() && source.size() <= kMaxSourceLength) {
            if (totalSourceChars + source.size() >
                kMaxTotalSourceChars) {
              *limitReached = true;
              out += QStringView(markdown).mid(i);
              i = n;
              break;
            }
            MathSpan span;
            span.display = true;
            span.start = i;
            span.end = close + 2;
            span.sourceStart = i + 2;
            span.sourceEnd = close;
            while (span.sourceStart < span.sourceEnd &&
                   markdown.at(span.sourceStart).isSpace())
              ++span.sourceStart;
            while (span.sourceEnd > span.sourceStart &&
                   markdown.at(span.sourceEnd - 1).isSpace())
              --span.sourceEnd;
            span.source =
                markdown.mid(span.sourceStart, span.sourceEnd - span.sourceStart);
            span.placeholder = placeholderToken(spans->size());
            spans->append(span);
            totalSourceChars += source.size();
            out += span.placeholder;
            i = close + 2;
            continue;
          }
        }
      } else if (i + 1 < n && markdown.at(i + 1) != QLatin1Char('$')) {
        // Pandoc-style guards reject interior whitespace, but real Markdown
        // documents often write "$ a $". Prefer the visible content when a
        // same-line pair exists; source positions still cover the trimmed TeX
        // body so editing preserves the author's spacing.
        // i only moves forward, so reuse the cached line end until the scan
        // crosses it; rescanning the tail for every formula start is O(n^2).
        if (cachedLineEnd < i) {
          cachedLineEnd = markdown.indexOf(QLatin1Char('\n'), i);
          if (cachedLineEnd < 0)
            cachedLineEnd = n;
        }
        const int lineEnd = cachedLineEnd;
        int scan = i + 1;
        int close = -1;
        while (scan < lineEnd) {
          const QChar scanChar = markdown.at(scan);
          if (scanChar == QLatin1Char('`')) {
            int run = 0;
            while (scan + run < lineEnd &&
                   markdown.at(scan + run) == QLatin1Char('`'))
              ++run;
            int search = scan + run;
            int afterCode = -1;
            while (search < lineEnd) {
              const int candidate = markdown.indexOf(QLatin1Char('`'), search);
              if (candidate < 0 || candidate >= lineEnd)
                break;
              int closeRun = 0;
              while (candidate + closeRun < lineEnd &&
                     markdown.at(candidate + closeRun) == QLatin1Char('`'))
                ++closeRun;
              if (!chargeScan(candidate - search + closeRun)) {
                scanBudgetExceeded = true;
                break;
              }
              if (closeRun == run) {
                afterCode = candidate + closeRun;
                break;
              }
              search = candidate + closeRun;
            }
            if (scanBudgetExceeded)
              break;
            if (afterCode < 0) {
              // An unmatched backtick is ordinary text, not a code span; keep
              // scanning so a later closing dollar still closes the formula.
              scan += run;
              continue;
            }
            scan = afterCode;
            continue;
          }
          if (!chargeScan(1)) {
            scanBudgetExceeded = true;
            break;
          }
          if (scanChar == QLatin1Char('$') &&
              !isEscapedAt(markdown, scan) &&
              !(markdown.at(i + 1).isDigit() && scan + 1 < lineEnd &&
                markdown.at(scan + 1).isDigit())) {
            close = scan;
            break;
          }
          ++scan;
        }
        if (scanBudgetExceeded)
          break;
        if (close > i + 1) {
          int sourceStart = i + 1;
          int sourceEnd = close;
          while (sourceStart < sourceEnd &&
                 markdown.at(sourceStart).isSpace())
            ++sourceStart;
          while (sourceEnd > sourceStart &&
                 markdown.at(sourceEnd - 1).isSpace())
            --sourceEnd;
          const QString source =
              markdown.mid(sourceStart, sourceEnd - sourceStart);
          if (!source.isEmpty() && source.size() <= kMaxSourceLength) {
            if (totalSourceChars + source.size() >
                kMaxTotalSourceChars) {
              *limitReached = true;
              out += QStringView(markdown).mid(i);
              i = n;
              break;
            }
            MathSpan span;
            span.source = source;
            span.start = i;
            span.end = close + 1;
            span.sourceStart = sourceStart;
            span.sourceEnd = sourceEnd;
            span.placeholder = placeholderToken(spans->size());
            spans->append(span);
            totalSourceChars += source.size();
            out += span.placeholder;
            i = close + 1;
            continue;
          }
        }
      }
    }
    out += ch;
    ++i;
  }
  if (scanBudgetExceeded) {
    *limitReached = true;
    out += QStringView(markdown).mid(i);
  }
  *output = out;
}

bool spanAt(const QString &markdown, int selectionStart, int selectionEnd,
            MathSpan *span, bool *limitReached) {
  QString output;
  QList<MathSpan> spans;
  bool limited = false;
  extractMathSpans(markdown, &output, &spans, &limited);
  if (limitReached)
    *limitReached = limited;
  const int start = qMin(selectionStart, selectionEnd);
  const int end = qMax(selectionStart, selectionEnd);
  for (const MathSpan &candidate : spans) {
    const bool overlaps = end > start
                              ? start < candidate.end && end > candidate.start
                              : start >= candidate.start && start < candidate.end;
    if (!overlaps)
      continue;
    if (span)
      *span = candidate;
    return true;
  }
  return false;
}

} // namespace MarkdownMath
