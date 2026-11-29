#pragma once
#include <string>
#include <string_view>
#include <vector>

namespace rill {

    
struct Source {
    std::string path;
    std::string text;
    // offset of each line's first char
    // One offset per line means line lookup doesn't have to 
    // rescan the whole file every time
    std::vector<size_t> line_starts;  

    static bool load(const std::string& path, Source& out);
    std::string_view line(int n) const;  
};

}  
