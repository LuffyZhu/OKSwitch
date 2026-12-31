#pragma once
#include "okswitch/media/MediaSource.hpp"

namespace okswitch::media {
std::string searchKey(std::string value);
int searchScore(const std::string& title, const std::string& keyword);

// Results append in arrival order. Reuse scores and sorted indices across
// batches. A filter change only rebuilds the list of visible indices.
class SearchIndex {
public:
    // Call when replacing a source list or replacing/removing existing results.
    void reset();
    bool refresh(const std::vector<SourceDefinition>& sources, const std::vector<SearchResult>& items,
                 const std::string& keyword, bool showDrama, int& sourceFilter);
    const std::vector<size_t>& sources() const { return sources_; }
    const std::vector<size_t>& visible() const { return visible_; }
private:
    bool initialized_ = false, showDrama_ = false;
    int filter_ = -1;
    size_t sourceCount_ = 0;
    std::string keyword_, key_;
    std::vector<int> scores_;
    std::vector<size_t> order_, sources_, visible_;
};
}
