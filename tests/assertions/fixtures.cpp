// clang-format off
// Inputs for lint:assertions (mise run test-assertions). Every function is
// listed in expected.txt as "name code-lines expects"; a line holds code when
// the lexer finds a token on it other than `{`, `}` or `;`. Not compiled into
// anything: clang-query only parses it, so the layout is deliberate.
#include "inline.h"

#define ALLOT_FIXTURE_DOUBLE(x) ((x) * 2)

// Comment delimiters inside string literals are text, not comments.
int urlInString() {
    const char *a = "http://x";
    const char *b = "/* not a comment";
    const char *c = "*/ still text";
    const char *d = "// nothing";
    int n = 0;
    return n;
}

// The lines of a raw string, and the one it ends on, hold the literal.
int rawString() {
    const char *a = R"x(
// not a comment
/* nor this
)x";
    int n = 0;
    return n;
}

// A block comment beside code leaves the code; comment-only lines don't count.
int blockBesideCode() {
    int a = 1; /* one */ int b = 2;
    /* only a
       comment */
    int c = /* mid */ 3;
    /* open */ int d = 4; /* close */
    // line comment
    return a + b + c + d;
}

int onlyComments() {
    // nothing
    /* here */
    /*
     * at all
     */
    return 0;
}

// Lines of braces and semicolons alone are not code.
int braceLines() {
    {
        {
            ;
        }
    }
    return 0;
}

// ALLOT_EXPECT expands to a call of allot::contractViolated; another macro
// doesn't, and neither does the macro's name in a string or a comment.
int macros(int x) {
    ALLOT_EXPECT(x > 0);
    ALLOT_EXPECT(x < 100);
    const int a = ALLOT_FIXTURE_DOUBLE(x);
    const int b = ALLOT_FIXTURE_DOUBLE(a);
    int c = ALLOT_FIXTURE_DOUBLE(b);
    return c;
}

int expectInText(int x) {
    const char *a = "ALLOT_EXPECT(x > 0)";
    // ALLOT_EXPECT(x > 0)
    /* ALLOT_EXPECT(x > 0) */
    const char *b = R"(ALLOT_EXPECT(x > 0))";
    static_cast<void>(a);
    static_cast<void>(b);
    return x;
}

// A lambda belongs to the function around it: its lines and its assertions.
int lambdas(int x) {
    auto twice = [](int v) {
        ALLOT_EXPECT(v >= 0);
        return v * 2;
    };
    auto inc = [&x] { return x + 1; };
    ALLOT_EXPECT(x > 0);
    return twice(x) + inc();
}

// A statement over several lines counts every line.
int multiLine(int a, int b) {
    int sum =
        a +
        b;
    const int product =
        a *
        b;
    return sum + product;
}

int oneLine(int x) { return x; }

// Code after the opening brace counts; the signature before it does not.
int sameLine(int a,
             int b) { int c = a;
    int d = b;
    int e = c + d;
    return e;
}
