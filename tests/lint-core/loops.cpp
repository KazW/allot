// clang-format off
// loop bound: this comment is far above and has code between it and the loop.
int a(int n) {
    int i = 0;
    while (i < n) ++i;
    do ++i; while (i < 9);
    // loop bound: n, i grows each time
    while (i < n) ++i;
    while (i < n) ++i;  // loop bound: n
    // an ordinary comment
    while (i < n) ++i;
    /* loop bound: block
       comment over two lines */
    while (i < n) ++i;
    for (;;) break;
    return i;
}
