// Converts a binary file (the .nnue net) into nnue_blob.cpp so it can be compiled into engine.exe.
// Built automatically by `make EMBED=1`:   embed_nnue <input.nnue> <output.cpp>
#include <cstdio>
#include <vector>
int main(int argc, char** argv) {
    if (argc < 3) { fprintf(stderr, "usage: embed_nnue <input> <output.cpp>\n"); return 1; }
    FILE* in = fopen(argv[1], "rb");
    if (!in) { fprintf(stderr, "cannot open %s\n", argv[1]); return 1; }
    std::vector<unsigned char> d; unsigned char buf[65536]; size_t n;
    while ((n = fread(buf, 1, sizeof buf, in)) > 0) d.insert(d.end(), buf, buf + n);
    fclose(in);
    FILE* out = fopen(argv[2], "wb");
    if (!out) { fprintf(stderr, "cannot write %s\n", argv[2]); return 1; }
    fprintf(out, "extern \"C\" { extern const unsigned char nnue_blob[]; extern const unsigned long long nnue_blob_size; }\n");
    fprintf(out, "const unsigned long long nnue_blob_size = %zuULL;\nconst unsigned char nnue_blob[] =\n", d.size());
    for (size_t i = 0; i < d.size(); i += 64) {
        fputc('"', out);
        for (size_t j = i; j < i + 64 && j < d.size(); j++) fprintf(out, "\\%03o", d[j]);
        fputs("\"\n", out);
    }
    fputs(";\n", out);
    fclose(out);
    printf("wrote %s (%zu bytes of net)\n", argv[2], d.size());
    return 0;
}
