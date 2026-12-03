# Reads clang's -Xclang -dump-raw-tokens output for ONE file on stdin and prints
# one finding per rule violation, as "file:line: rule: message". Used by
# .mise/tasks/lint/core; `mise run test-lint-core` runs it over tests/lint-core.
#
# Nothing here reads source text: the lexer decides what is a comment, a string
# or a name, so `throw` in a comment or a string is no `throw`. Set on the
# command line:
#   file=PATH     the name to print
#   io=1          allow the I/O rule's names and headers (the one file that
#                 writes the assertion message to stderr)
#   loops=FILE    "path<TAB>line" per while/do statement the AST found
#                 (clang-query); each needs a "loop bound:" comment (C2)

# A token record ends with its location (and flags), whatever the text before it
# holds: a raw string spreads over several lines of dump. Collect until that end.
{ rec = (rec == "" ? $0 : rec "\n" $0) }
$0 !~ /Loc=<[^>]*>[ \t]*(\[[A-Za-z ]*\][ \t]*)*$/ { next }
{
  kind = rec; sub(/[ \t].*$/, "", kind)
  text = rec; sub(/^[^ \t]+[ \t]+\x27/, "", text)
  tail = $0; match(tail, /\x27[ \t]+Loc=<[^>]*>.*$/)
  flags = substr(tail, RSTART)
  text = substr(text, 1, length(text) - RLENGTH)
  loc = $0; sub(/^.*Loc=</, "", loc); sub(/>.*$/, "", loc)
  n = split(loc, p, ":"); line = p[n - 1] + 0
  rec = ""
  # The token after a comment starts where the comment ends, so its line is
  # the comment's last line (the spelling's newlines are escaped differently
  # by different clang versions; the location is not).
  if (cstart) {
    for (l = cstart; l <= line; l++) { comment[l] = 1; if (cbound) bound[l] = 1 }
    cstart = 0
  }
  if (kind == "unknown" && text ~ /^([ \t\n]|\\[nrtfv])*$/) next
  if (kind == "comment") { cstart = line; cbound = (text ~ /loop bound:/); next }
  nt++
  tk[nt] = kind; tx[nt] = text; tl[nt] = line
  sol[nt] = (flags ~ /StartOfLine/)
  code[line] = 1
}

function report(i, rule, msg) { printf "%s:%d: %s: %s\n", file, tl[i], rule, msg }

function ident(i) { return i >= 1 && i <= nt && tk[i] == "raw_identifier" }

# The header named by the include directive whose name starts at token i, as
# "<name>" or "\"name\"".
function headerAt(i,    s, j) {
  if (tk[i] == "string_literal") return tx[i]
  if (tk[i] != "less") return ""
  s = ""
  for (j = i + 1; j <= nt && tl[j] == tl[i] && tk[j] != "greater"; j++) s = s tx[j]
  return s
}

function checkInclude(i, h,    name) {
  if (h == "") return
  name = h
  # A quoted name is spelled with escaped quotes in the dump (\"name\").
  gsub(/\\/, "", name)
  if (substr(name, 1, 1) == "\"") name = substr(name, 2, length(name) - 2)
  if (!io && name ~ /^(iostream|istream|ostream|fstream|cstdio|stdio\.h|filesystem|thread|mutex|shared_mutex|condition_variable|future|random|ctime|time\.h|unistd\.h|fcntl\.h|dirent\.h|csignal|signal\.h|syncstream|sys\/.*)$/) {
    report(i, "C14", "no I/O, clock, process, thread or random header (<" name ">): the core asks a port")
    return
  }
  if (name ~ /^(exception|stdexcept)$/) report(i, "C11", "no exception header (<" name ">): errors are values")
  else if (name ~ /^(typeinfo|typeindex)$/) report(i, "C12", "no RTTI header (<" name ">)")
  else if (name ~ /^(csetjmp|setjmp\.h)$/) report(i, "C1", "no setjmp/longjmp (<" name ">)")
  else if (name ~ /^(cstdarg|stdarg\.h)$/) report(i, "C9", "no varargs (<" name ">)")
  else if (!io && name ~ /^(Qt[A-Za-z]+\/)?(QFile|QDir|QFileInfo|QSaveFile|QDirIterator|QTemporaryFile|QTemporaryDir|QProcess|QStandardPaths|QFileSystemWatcher|QSettings|QIODevice|QTextStream|QDebug|QLoggingCategory|QThread|QThreadPool|QMutex|QWaitCondition|QSemaphore|QTimer|QElapsedTimer|QRandomGenerator|QSocketNotifier|QDBus[A-Za-z]*|QLocalSocket|QSql[A-Za-z]*|QNetwork[A-Za-z]*|QtConcurrent|QFuture[A-Za-z]*)$/ || name ~ /^Qt(Core|Sql|Network|Concurrent|DBus|Gui|Qml|Quick|Widgets)$/)
    report(i, "C14", "no Qt I/O, thread, timer or umbrella header (<" name ">): the core asks a port")
}

# A preprocessor directive starts at token i (a `#` first on its line).
function checkDirective(i,    d, h) {
  if (!ident(i + 1) || tl[i + 1] != tl[i]) return
  d = tx[i + 1]
  if (d == "include") { checkInclude(i + 2, headerAt(i + 2)); return }
  if (d == "pragma" && ident(i + 2) && tx[i + 2] == "once") return
  if (d == "define" && ident(i + 2) && tx[i + 2] == "ALLOT_EXPECT") return
  report(i, "C8", "no preprocessor beyond #include, #pragma once and the ALLOT_EXPECT definition (#" d ")")
}

function checkName(i,    t, prev) {
  t = tx[i]
  prev = (i > 1 ? tx[i - 1] : "")
  if (t == "throw" || t == "try" || t == "catch")
    report(i, "C11", "no `" t "`: errors are values (Outcome or an optional)")
  else if (t == "dynamic_cast" || t == "typeid")
    report(i, "C12", "no RTTI (`" t "`): polymorphism only through port interfaces")
  else if (t == "reinterpret_cast" || t == "const_cast" || t == "qobject_cast")
    report(i, "C9", "no `" t "`")
  else if (t == "goto" || t == "setjmp" || t == "longjmp")
    report(i, "C1", "no `" t "`")
  else if (t == "new" || (t == "delete" && prev != "="))
    report(i, "C3", "no `" t "`: owning containers, ports are references")
  else if (t ~ /^(unique_ptr|shared_ptr|weak_ptr|auto_ptr|make_unique|make_shared|allocate_shared|malloc|calloc|realloc)$/)
    report(i, "C3", "no `" t "`: owning containers, ports are references")
  else if (!io && t ~ /^(fopen|freopen|fdopen|popen|fread|fwrite|fgets|fputs|fgetc|fputc|puts|gets|putchar|getchar|printf|fprintf|vprintf|vfprintf|dprintf|scanf|fscanf|vscanf|stdin|stdout|stderr|cout|cerr|clog|cin|ifstream|ofstream|fstream|qDebug|qInfo|qWarning|qCritical|qFatal|currentDateTime|currentDateTimeUtc|currentMSecsSinceEpoch|currentSecsSinceEpoch|random_device|QFile|QDir|QProcess|QThread|QTimer|QRandomGenerator|QStandardPaths|QSettings|QTextStream|QSaveFile|QFileInfo|QDirIterator|QElapsedTimer)$/)
    report(i, "C14", "no I/O, clock, process, thread or random facility (`" t "`): the core asks a port")
  else if (!io && t ~ /^(getenv|system|rand|srand|time|clock)$/ && prev == "::" && i > 2 && tx[i - 2] == "std")
    report(i, "C14", "no I/O, clock, process, thread or random facility (`std::" t "`): the core asks a port")
  else if (!io && t == "now" && prev == "::" && tk[i + 1] == "l_paren")
    report(i, "C14", "no clock read (`::now()`): ask the Clock port")
}

END {
  if (cstart) { comment[cstart] = 1; if (cbound) bound[cstart] = 1 }
  for (i = 1; i <= nt; i++) {
    if (tk[i] == "hash" && sol[i]) { checkDirective(i); directive[tl[i]] = 1 }
    else if (ident(i) && !directive[tl[i]]) checkName(i)
  }
  # C2: a while/do statement the AST found needs "loop bound:" in a comment on
  # its line, or in the comment-only lines right above it.
  while ((getline row < loops) > 0) {
    split(row, r, "\t")
    if (r[1] != file) continue
    l = r[2] + 0
    ok = bound[l]
    for (u = l - 1; !ok && u >= 1 && comment[u] && !code[u]; u--) ok = bound[u]
    if (!ok) printf "%s:%d: C2: a while/do loop needs a `// loop bound: ...` comment naming its bound\n", file, l
  }
}
