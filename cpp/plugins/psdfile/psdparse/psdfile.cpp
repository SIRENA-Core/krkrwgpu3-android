#include <iostream>
#include <fstream>
#include "psdparse.h"
#include "psdfile.h"

using namespace psd;

namespace {
    const char kEmptyFileByte = 0;
}

bool PSDFile::FileBuffer::open(const char *filename) {
    close();

    std::ifstream file(filename, std::ios::binary);
    if(!file) {
        return false;
    }

    file.seekg(0, std::ios::end);
    const std::streamoff length = file.tellg();
    if(length < 0) {
        return false;
    }
    file.seekg(0, std::ios::beg);

    buffer.resize(static_cast<size_t>(length));
    if(length > 0 &&
       !file.read(buffer.data(), static_cast<std::streamsize>(length))) {
        buffer.clear();
        return false;
    }

    opened = true;
    return true;
}

void PSDFile::FileBuffer::close() {
    std::vector<char>().swap(buffer);
    opened = false;
}

PSDFile::FileBuffer::iterator PSDFile::FileBuffer::begin() const {
    return buffer.empty() ? &kEmptyFileByte : buffer.data();
}

PSDFile::FileBuffer::iterator PSDFile::FileBuffer::end() const {
    return buffer.empty() ? &kEmptyFileByte : buffer.data() + buffer.size();
}

// psdファイルをロードする
bool PSDFile::load(const char *filename) {
    clearData();

    isLoaded = false;

    in.open(filename);
    if(!in.is_open()) {
        std::cerr << "could not open input file: '" << filename << "'"
                  << std::endl;
        return false;
    }

    typedef FileBuffer::iterator iterator_type;
    iterator_type iter = in.begin();
    iterator_type end = in.end();

    psd::Parser<iterator_type> parser(*this);
    bool r = parse(iter, end, parser);
    if(r && iter == end) {
        dprint("succeeded\n");
        isLoaded = processParsed();
    } else {
        std::cerr << "failed\n";
        in.close();
    }

    return isLoaded;
}
