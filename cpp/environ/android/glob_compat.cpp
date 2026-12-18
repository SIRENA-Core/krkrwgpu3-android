// Minimal POSIX glob/globfree for Android API < 28 (bionic added glob in 28).
// Only compiled when ANDROID_PLATFORM is below android-28; FFmpeg's static
// libavformat (img2dec) otherwise leaves an unresolved glob reference.

#include <dirent.h>
#include <fnmatch.h>
#include <glob.h>
#include <sys/stat.h>

#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

namespace
{
void FreeResult(glob_t* pglob)
{
    if (!pglob)
        return;
    if (pglob->gl_pathv)
    {
        for (size_t i = 0; i < pglob->gl_pathc; ++i)
            std::free(pglob->gl_pathv[i]);
        std::free(pglob->gl_pathv);
    }
    pglob->gl_pathv = nullptr;
    pglob->gl_pathc = 0;
    pglob->gl_matchc = 0;
}
} // namespace

extern "C" int glob(const char* pattern,
                    int flags,
                    int (*errfunc)(const char*, int),
                    glob_t* pglob)
{
    if (!pattern || !pglob)
        return GLOB_NOSPACE;
    const bool append = (flags & GLOB_APPEND) && pglob->gl_pathv != nullptr;
    if (!append)
    {
        pglob->gl_pathv = nullptr;
        pglob->gl_pathc = 0;
        pglob->gl_matchc = 0;
        pglob->gl_flags = 0;
    }
    pglob->gl_flags = flags;
    pglob->gl_errfunc = errfunc;

    std::vector<std::string> matches;
    if (append)
    {
        matches.reserve(pglob->gl_pathc);
        for (size_t i = 0; i < pglob->gl_pathc; ++i)
            matches.emplace_back(pglob->gl_pathv[i]);
    }

    std::string path(pattern);
    std::string dir;
    std::string base;
    const size_t slash = path.find_last_of('/');
    if (slash == std::string::npos)
    {
        dir = ".";
        base = path;
    }
    else
    {
        dir = slash == 0 ? "/" : path.substr(0, slash);
        base = path.substr(slash + 1);
    }

    if (base.empty())
    {
        matches.push_back(path);
    }
    else if (base.find_first_of("*?[") == std::string::npos)
    {
        struct stat info {};
        if (stat(path.c_str(), &info) == 0)
        {
            std::string item = path;
            if ((flags & GLOB_MARK) && S_ISDIR(info.st_mode))
                item.push_back('/');
            matches.push_back(std::move(item));
        }
        else if (flags & GLOB_NOCHECK)
        {
            matches.push_back(path);
        }
    }
    else
    {
        DIR* handle = opendir(dir.c_str());
        if (handle)
        {
            while (struct dirent* entry = readdir(handle))
            {
                const char* name = entry->d_name;
                if (name[0] == '.' && base[0] != '.')
                    continue;
                if (fnmatch(base.c_str(), name, 0) != 0)
                    continue;
                std::string candidate = slash == std::string::npos
                                            ? std::string(name)
                                            : (dir == "/" ? "/" + std::string(name)
                                                          : dir + "/" + name);
                if (flags & GLOB_MARK)
                {
                    struct stat info {};
                    if (stat(candidate.c_str(), &info) == 0 && S_ISDIR(info.st_mode))
                        candidate.push_back('/');
                }
                matches.push_back(std::move(candidate));
            }
            closedir(handle);
        }
        if (matches.empty() && (flags & GLOB_NOCHECK))
            matches.push_back(path);
    }

    if (!append && matches.empty())
    {
        FreeResult(pglob);
        return (flags & GLOB_NOCHECK) ? 0 : GLOB_NOMATCH;
    }
    if (!(flags & GLOB_NOSORT) && matches.size() > 1)
    {
        for (size_t i = 0; i + 1 < matches.size(); ++i)
            for (size_t j = i + 1; j < matches.size(); ++j)
                if (matches[j] < matches[i])
                    std::swap(matches[i], matches[j]);
    }

    const size_t offsets = (flags & GLOB_DOOFFS) ? pglob->gl_offs : 0;
    char** array =
        static_cast<char**>(std::calloc(offsets + matches.size() + 1, sizeof(char*)));
    if (!array)
    {
        if (!append)
            FreeResult(pglob);
        return GLOB_NOSPACE;
    }
    for (size_t i = 0; i < matches.size(); ++i)
    {
        array[offsets + i] = strdup(matches[i].c_str());
        if (!array[offsets + i])
        {
            for (size_t j = 0; j < i; ++j)
                std::free(array[offsets + j]);
            std::free(array);
            if (!append)
                FreeResult(pglob);
            return GLOB_NOSPACE;
        }
    }
    if (append)
        std::free(pglob->gl_pathv);
    pglob->gl_pathv = array;
    pglob->gl_pathc = matches.size();
    pglob->gl_matchc = matches.size();
    pglob->gl_offs = offsets;
    return 0;
}

extern "C" void globfree(glob_t* pglob)
{
    FreeResult(pglob);
}
