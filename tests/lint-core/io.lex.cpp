// clang-format off
#include <cstdio>
#include <fstream>
#include <iostream>
#include <filesystem>
#include <thread>
#include <random>
#include <ctime>
#include <sys/stat.h>
#include <QFile>
#include <QtCore/QProcess>
#include <QtCore>
#include <chrono>
void a() { std::printf("x"); std::fopen("f", "r"); std::cout << 1; }
auto b() { return std::chrono::system_clock::now(); }
void c() { qDebug(); }
long d() { return std::time(nullptr); }
#include "filesystem"
