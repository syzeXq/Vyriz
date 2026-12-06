#include "../src/ocr_table.h"
#include <cstdio>

int main() {
    const std::vector<OcrWord> words{
        {2, {170, 37, 195, 49}, L"29"},
        {0, {15, 7, 42, 19}, L"Sales"}, {0, {45, 7, 67, 19}, L"rep"},
        {0, {104, 7, 137, 19}, L"Region"}, {0, {167, 7, 210, 19}, L"Amount"},
        {1, {15, 22, 52, 34}, L"Alice"}, {7, {104, 22, 132, 34}, L"East"}, {1, {154, 22, 195, 34}, L"-12.50"},
        {2, {15, 37, 38, 49}, L"Bob"}
    };
    const OcrTable expected{{L"Sales rep", L"Region", L"Amount"},
        {L"Alice", L"East", L"-12.50"}, {L"Bob", L"", L"29"}};
    auto table = BuildOcrTable(words);
    if (table != expected) return 1;
    std::puts("PASS infer rows and columns from geometry and retain a blank cell");
    table[2][1] = L"=1+1";
    table[2][2] = L"edited\tvalue";
    if (OcrTableText(table) != L"Sales rep\tRegion\tAmount\r\nAlice\tEast\t-12.50\r\nBob\t'=1+1\tedited value") return 2;
    std::puts("PASS export edited cells, safe formula-like text, and signed numbers as TSV");
}
