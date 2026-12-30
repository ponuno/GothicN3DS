#include "game/questlog.h"
#include <algorithm>

void QuestLog::moveToTop(std::string_view name) {
  for(size_t i=0; i<quests.size(); ++i)
    if(quests[i].name==name) {
      std::rotate(quests.begin()+ptrdiff_t(i),quests.begin()+ptrdiff_t(i)+1,quests.end());
      return;
      }
  }
