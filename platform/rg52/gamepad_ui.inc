// Included in PortUi::Impl. Keep the script-backed commands and selection
// model, but compose every page directly into the game viewport.
using Page = g3::InventoryPanel;
bool quickOpen = false;
int quickIndex = 0, journalEntry = 0;
void loadGamepadPicture(std::string name, g3::UiPicture& pic) {
    if (name.empty()) return;
    const auto dot = name.find_last_of('.');
    if (dot != std::string::npos) name.resize(dot);
    if (!name.ends_with("-C") && !name.ends_with("-c")) name += "-C";
    name += ".TEX";
    try {
        auto file = Resources::getFileBuffer(name);
        if (!file) return;
        zenkit::Texture source;
        source.load(file.get());
        const auto w = source.width(), h = source.height();
        if (!w || !h || w>2048 || h>2048) return;
        const auto rgba = source.as_rgba8();
        if (rgba.size()!=size_t(w)*h*4) return;
        std::vector<u16> pixels(w*h);
        for (size_t i=0;i<pixels.size();++i) {
            const auto* p=&rgba[4*i];
            pixels[i]=u16((p[0]>>4)<<12 | (p[1]>>4)<<8 | (p[2]>>4)<<4 | (p[3]>>4));
        }
        pic.tex=g3::gfx::uiTextureCreateRGBA4(u16(w),u16(h),pixels.data());
        pic.width=pic.origW=u16(w);
        pic.height=pic.origH=u16(h);
    } catch (const std::exception& e) {
        std::fprintf(stderr,"gamepad theme fallback: %s\n",e.what());
    }
}

bool padInput(Gothic& g, const OpenGothicPanelInput& in, g3::PanelInput& pin) {
    if (panel.open() || isDialogActive() || docActive || trading) quickOpen = false;
    if (panel.assigning() && in.radialSlot>=0) {
        panel.selectPickerSlot(in.radialSlot);
        pin.left=pin.right=pin.up=pin.down=false;
    }
    if (panel.page()==Page::PAGE_INVENTORY && !panel.assigning() && in.selectHeld &&
        !in.select && (in.prevTab || in.nextTab || in.drop)) {
        if (in.drop) {
            panel.openPage(Page::PAGE_PLAY);
            quickOpen=true;
        } else {
            journalEntry=0;
            panel.openPage(in.prevTab ? Page::PAGE_DIARY : Page::PAGE_CHARACTER);
        }
        return true;
    }
    if (quickOpen) {
        if(in.radialSlot>=0 && in.radialSlot!=quickIndex) {
            quickIndex=in.radialSlot;
            ogDiag("ui: radial slot=%d",quickIndex);
        }
        if (in.back || in.quickMenu || in.select) quickOpen = false;
        else if (in.confirm) {
            quickOpen = false;
            quickUse(quickIndex);
        } else if (in.radialSlot<0) {
            int step = int(in.right || in.nextTab) - int(in.left || in.prevTab);
            if (in.up || in.down) step = 5;
            quickIndex = (quickIndex + step + g3::QUICK_SLOTS) % g3::QUICK_SLOTS;
        }
        return true;
    }
    if (!panel.open() && !isDialogActive() && !docActive && !trading && (in.quickMenu || in.select || in.torch)) {
        auto* session = g.gameSession();
        if (!session || !session->script()->dmaCanOpenInventory() ||
            (g.world() && g.world()->script().dmaCutsceneMenuBlocked())) return true;
        if (in.torch) {
            auto* hero=g.player();
            if (!hero || hero->isDown() || hero->isInAir() || hero->isSwim() || hero->isDive() ||
                hero->interactive() || hero->isAiBusy() || hero->weaponState()!=WeaponState::NoWeapon ||
                hero->world().isCutsceneLock()) return true;
            if (hero->isUsingTorch()) {
                hero->setTorch(false);
                return true;
            }
            for (auto it=hero->inventory().iterator(Inventory::T_Inventory); it.isValid(); ++it) {
                if ((u32(it->itemFlag()) & ITM_TORCH)!=0) {
                    useItemAction(it->clsId());
                    return true;
                }
            }
            setMessage("Нет факела");
            return true;
        }
        if (in.quickMenu || in.drop) {
            quickOpen = true;
            if(in.radialSlot>=0) quickIndex=in.radialSlot;
            return true;
        }
        journalEntry = 0;
        panel.openPage(in.prevTab ? Page::PAGE_DIARY : in.nextTab ? Page::PAGE_CHARACTER : Page::PAGE_INVENTORY);
        pin = {};
    }
    if (panel.page() == Page::PAGE_DIARY) {
        const bool hasBest = dmaLogAvailable[0];
        const bool hasBounty = dmaLogAvailable[1];
        if ((hasBest || hasBounty) && (pin.prevTab || pin.nextTab)) {
            int sections[6];
            int n = 0;
            for (int s = 0; s < 4; ++s) sections[n++] = s;
            if (hasBest) sections[n++] = 4;
            if (hasBounty) sections[n++] = 5;
            const int cur = dmaDiarySection == 0 ? panel.diaryTab()
                            : (dmaDiarySection == 1 ? 4 : 5);
            int idx = 0;
            for (int i = 0; i < n; ++i) if (sections[i] == cur) idx = i;
            idx = (idx + (pin.nextTab ? 1 : n - 1)) % n;
            const int target = sections[idx];
            journalEntry = 0;
            if (target <= 3) {
                dmaDiarySection = 0;
                dmaDiaryCard = 0;
                dmaDiaryPage = 0;
                // The panel keeps its last regular tab while a DMA section is open.
                pin.nextTab = target == (panel.diaryTab()+1)%4;
                pin.prevTab = target == (panel.diaryTab()+3)%4;
            } else {
                dmaDiarySection = (target == 4 ? 1 : 2);
                dmaDiaryCard = 0;
                dmaDiaryPage = 0;
                pin.prevTab = pin.nextTab = false;
            }
        }
        if (dmaDiarySection != 0) {
            pin.prevTab = pin.nextTab = false;
            const int count = int(dmaLogCache[dmaDiarySection - 1].cards.size());
            if (pin.up) {
                dmaDiaryCard = std::max(0, dmaDiaryCard - 1);
                dmaDiaryPage = 0;
                pin.up = false;
            }
            if (pin.down) {
                dmaDiaryCard = std::min(std::max(0, count - 1), dmaDiaryCard + 1);
                dmaDiaryPage = 0;
                pin.down = false;
            }
            if (pin.left) {
                dmaDiaryPage = std::max(0, dmaDiaryPage - 1);
                pin.left = pin.right = false;
            }
            if (pin.right) {
                ++dmaDiaryPage;
                pin.left = pin.right = false;
            }
        } else {
            if (pin.up || pin.down || pin.nextTab || pin.prevTab) journalEntry = 0;
            if (pin.left) journalEntry = std::max(0, journalEntry - 1);
            if (pin.right) ++journalEntry;
        }
    }
    return false;
}

void drawGamepad(g3::Ui& ui) {
    using namespace g3::ui;
    const int lh = g3::Ui::lineHeight(TEXT);
    char buf[128];
    auto label = [&](int x, int y, const char* text, int width, u32 color = WHITE) {
        std::string s(text);
        while (!s.empty() && ui.measure(s.c_str()) > width) {
            size_t n = s.size()-1;
            while (n && (static_cast<unsigned char>(s[n]) & 192) == 128) --n;
            s.resize(n);
        }
        ui.text(x,y,s.c_str(),color);
    };
    auto footer = [&](const char* text) {
        ui.rect(0,220,400,240,0x080604D8u);
        ui.text(200,223,text,GOLD,TEXT,CENTER);
    };
    auto texture = [&](const char* name,int x,int y,int r,int b) {
        auto* pic = overlayPicture(name);
        if (!pic || !pic->loaded()) return false;
        g3::drawUiPicture(ui,*pic,x,y,r,b);
        return true;
    };
    const auto page = panel.page();
    if (page == Page::PAGE_DIALOG || (view.talk.active && !trading)) {
        const auto& t = view.talk;
        if (t.saying) {
            const int heading = subtitleName.empty() ? 0 : lh;
            const int height = 12+heading+4*lh;
            const int y = subtitleBottom ? 216-height : 4;
            if (!texture("DLG_AMBIENT.TGA",8,y,392,y+height))
                ui.rect(8,y,392,y+height,0x080604B0u);
            if (heading) ui.text(200,y+4,subtitleName.c_str(),WHITE,TEXT,CENTER);
            const u32 rgba = (subtitleColor<<8) | (subtitleColor>>24);
            drawWrapped(ui,20,y+5+heading,360,t.line,rgba,TEXT,4);
            ui.keyHint(310,220,"B",g3::tr("Пропустить"),GOLD);
        } else if (t.choosing && t.count) {
            const int sel = std::clamp(panel.talkCursor(),0,int(t.count)-1);
            const int first = std::max(0,sel-3);
            const int end = std::min(int(t.count),first+4);
            const int row = 2*lh+3;
            int y = 214-(end-first)*row;
            if (!texture("DLG_CHOICE.TGA",10,y-4,390,218))
                ui.box(10,y-4,390,218,0x0B0906E0u);
            for (int i=first;i<end;++i,y+=row) {
                if (i==sel) ui.rect(13,y,387,y+row-1,0x70552D98u);
                drawWrapped(ui,20,y+1,360,t.items[i],i==sel ? GOLD : WHITE,TEXT,2);
            }
            std::snprintf(buf,sizeof(buf),"%d / %d     A  Выбрать     B  Назад",sel+1,int(t.count));
            footer(buf);
        }
        return;
    }
    if (quickOpen || panel.assigning()) {
        const int sel = quickOpen ? quickIndex : panel.pickerSlot();
        ui.rect(0,0,400,240,0x00000080u);
        for (int i=0;i<g3::QUICK_SLOTS;++i) {
            const float angle = 6.2831853f*i/g3::QUICK_SLOTS;
            const int x = 200+int(124*std::sin(angle)), y = 110-int(82*std::cos(angle));
            ui.box(x-19,y-19,x+19,y+19,i==sel ? 0x916629FFu : 0x120E09D0u);
            if (view.quickCount[i]) ui.icon(x-16,y-16,view.quickIcon[i],view.quickTint[i],2);
            std::snprintf(buf,sizeof(buf),"%d",(i+1)%10);
            ui.text(x-16,y-17,buf,i==sel ? WHITE : GOLD);
        }
        texture("QUICKMENU_SELECTEDITEM.TGA",116,84,284,136);
        ui.text(200,91,quickOpen ? "Быстрый доступ" : "Выбор слота",GOLD,TEXT,CENTER);
        drawWrapped(ui,130,110,140,view.quickName[sel],WHITE,TEXT,3);
        footer(quickOpen ? "Стик / LB / RB  Слот     A  Использовать     B  Назад" : "Стик  Слот     A  Назначить     B  Назад");
        return;
    }
    if (page == Page::PAGE_LOCK) {
        ui.box(76,166,324,215);
        std::snprintf(buf,sizeof(buf),"Отмычки: %d      %d / %d",view.chest.picks,view.chest.progress,view.chest.length);
        ui.text(200,172,buf,GOLD,TEXT,CENTER);
        ui.text(200,192,view.chest.text,WHITE,TEXT,CENTER);
        footer("LB  Влево     RB  Вправо     B  Отмена");
        return;
    }
    if (page == Page::PAGE_DIARY) {
        if (dmaDiarySection != 0) {
            const auto& sec = dmaLogCache[dmaDiarySection - 1];
            const bool bounty = dmaDiarySection == 2;
            ui.box(6,8,394,217,0x100C08F0u);
            ui.text(200,13,bounty ? "Журнал наград" : "Бестиарий",GOLD,TITLE,CENTER);
            if (!sec.unlocked) {
                ui.text(200,104,"Раздел ещё не открыт",GREY,TEXT,CENTER);
                footer("LB / RB  Раздел");
                return;
            }
            if (sec.cards.empty()) {
                ui.text(200,104,"Нет записей",GREY,TEXT,CENTER);
                if (!sec.info.empty()) ui.text(200,122,sec.info.c_str(),WHITE,TEXT,CENTER);
                footer("LB / RB  Раздел");
                return;
            }
            dmaDiaryCard = std::clamp(dmaDiaryCard,0,int(sec.cards.size())-1);
            const auto& card = sec.cards[dmaDiaryCard];
            if (!card.back.empty()) {
                if (g3::UiPicture* pic = overlayPicture(card.back); pic && pic->loaded())
                    g3::drawUiPicture(ui,*pic,10,30,390,195,0xFFFFFFB0u);
            }
            ui.text(200,32,card.title.c_str(),GOLD,TEXT,CENTER);
            auto wrapLines = [&](const std::string& text, int width) {
                std::vector<std::string> out;
                if (text.empty()) return out;
                size_t p = 0;
                while (p < text.size()) {
                    if (text[p] == '\n') { out.emplace_back(); ++p; continue; }
                    size_t e = text.find_first_of(" \n", p);
                    if (e == std::string::npos) e = text.size();
                    std::string trial = out.empty() || out.back().empty() ? text.substr(p,e-p)
                                                                          : out.back()+" "+text.substr(p,e-p);
                    if (!out.empty() && !out.back().empty() && ui.measure(trial.c_str(),TEXT) > width) {
                        out.emplace_back(text.substr(p,e-p));
                    } else {
                        if (out.empty()) out.emplace_back();
                        out.back() = trial;
                    }
                    p = e;
                    while (p < text.size() && text[p] == ' ') ++p;
                }
                return out;
            };
            auto lines = wrapLines(card.text, 360);
            if (!card.details.empty()) {
                lines.emplace_back();
                auto extra = wrapLines(card.details, 360);
                lines.insert(lines.end(), extra.begin(), extra.end());
            }
            const int perPage = 10;
            const int pages = std::max(1, (int(lines.size()) + perPage - 1) / perPage);
            dmaDiaryPage = std::clamp(dmaDiaryPage, 0, pages - 1);
            int y = 46;
            for (int i = dmaDiaryPage * perPage; i < int(lines.size()) && i < (dmaDiaryPage + 1) * perPage; ++i, y += lh)
                ui.text(18, y, lines[size_t(i)].c_str(), WHITE, TEXT);
            std::snprintf(buf,sizeof(buf),"%d / %d    Стр. %d / %d",dmaDiaryCard+1,int(sec.cards.size()),dmaDiaryPage+1,pages);
            ui.text(380,200,buf,GOLD,TEXT,RIGHT);
            if (!sec.info.empty()) ui.text(18,200,sec.info.c_str(),GREY,TEXT);
            footer("LB / RB  Раздел    Вверх / вниз  Запись    Влево / вправо  Страница");
            return;
        }
        const char* tabs[] = {"Текущие","Выполненные","Проваленные","Заметки"};
        ui.box(6,8,394,217,0x100C08F0u);
        ui.text(200,14,tabs[panel.diaryTab()],GOLD,TITLE,CENTER);
        const int topic = panel.topic();
        if (topic >= 0 && u32(topic)<view.topicCount) {
            const auto& t = view.topics[topic];
            drawWrapped(ui,18,40,362,t.name,GOLD,TEXT,2);
            journalEntry = std::clamp(journalEntry,0,std::max(0,int(t.count)-1));
            int y = 45+2*lh;
            for (int i=journalEntry;i<t.count && t.first+i<int(view.entryCount) && y+lh<197;++i)
                y += drawWrapped(ui,18,y,360,view.entries[t.first+i],WHITE,TEXT,(197-y)/lh)+5;
            std::snprintf(buf,sizeof(buf),"Запись %d / %d",t.count ? journalEntry+1 : 0,t.count);
            ui.text(380,199,buf,GOLD,TEXT,RIGHT);
        } else ui.text(200,102,"Нет записей",GREY,TEXT,CENTER);
        footer("LB / RB  Раздел    Вверх / вниз  Задание    Влево / вправо  Запись");
        return;
    }
    if (page == Page::PAGE_CHARACTER) {
        const auto& s = view.sheet;
        ui.box(14,8,386,217,0x100C08F0u);
        ui.text(200,14,s.name,GOLD,TITLE,CENTER);
        if (panel.showingTalents() || panel.showingSkills()) {
            const int first = panel.sheetOffset();
            for (int i=first;i<first+panel.sheetRows();++i) {
                const int y = 40+(i-first)*14;
                if (panel.showingTalents() && i<int(s.talentCount)) {
                    const auto& t = s.talents[i];
                    label(25,y,t.name,172);
                    label(200,y,t.level,115,GOLD);
                    if (t.meaning!=g3::InventoryView::Sheet::Talent::NONE_SHOWN) {
                        std::snprintf(buf,sizeof(buf),"%d%%",t.value);
                        ui.text(372,y,buf,WHITE,TEXT,RIGHT);
                    }
                } else if (panel.showingSkills() && i<int(s.skillCount)) label(25,y,s.skills[i].name,345);
            }
        } else {
            label(26,36,s.guild,215,GOLD);
            if (auto* chapter=menuTextOr("MENU_ITEM_CHAPTER",nullptr)) {
                std::snprintf(buf,sizeof(buf),"Глава %s",chapter);
                ui.text(374,36,buf,GOLD,TEXT,RIGHT);
            }
            ui.rect(24,53,376,54,0x917044FFu);
            ui.rect(199,60,200,192,0x91704480u);
            auto stat = [&](int col,int row,const char* title,const std::string& value,const char* key=nullptr) {
                const int x=25+col*182, y=58+row*17;
                label(x,y,title,std::max(0,164-ui.measure(value.c_str())));
                u32 color=GOLD;
                if (key) {
                    if (auto* raw=menuTextOr(("COLOR:"+std::string(key)).c_str(),nullptr)) {
                        const u32 c=u32(std::strtoul(raw,nullptr,10));
                        color=(c<<8)|(c>>24);
                    }
                }
                ui.text(x+168,y,value.c_str(),color,TEXT,RIGHT);
            };
            using std::to_string;
            stat(0,0,"Уровень",menuTextOr("MENU_ITEM_LEVEL_BADGE",to_string(s.level).c_str()));
            std::snprintf(buf,sizeof(buf),"%d / %d",s.exp,s.expNext);
            stat(0,1,"Опыт",menuTextOr("MENU_ITEM_LEVEL_NEXT",buf));
            stat(0,2,"Очки обучения",to_string(s.learn));
            stat(0,3,"Сила",to_string(s.strength));
            stat(0,4,"Ловкость",to_string(s.dexterity));
            stat(0,5,"Здоровье",to_string(view.hp)+"/"+to_string(view.hpMax));
            stat(0,6,"Мана",to_string(view.mana)+"/"+to_string(view.manaMax));
            stat(0,7,"Регенерация маны",menuTextOr("MENU_ITEM_MANAREGEN_SKILL","-"));
            const char* armor[]={"Защита: оружие","Стрелы","Огонь","Магия"};
            const char* weapons[]={"Одноручное","Двуручное","Лук","Арбалет"};
            const char* fightKeys[]={"MENU_FIGHT_1H","MENU_FIGHT_2H","MENU_FIGHT_BOW","MENU_FIGHT_CBOW"};
            for (int i=0;i<4;++i) {
                stat(1,i,armor[i],to_string(s.protection[i]));
                stat(1,i+4,weapons[i],menuTextOr(fightKeys[i],"-"),fightKeys[i]);
            }
            label(24,196,s.melee,170); label(206,196,s.armor,170);
        }
        footer("LB / RB  Страница     B  Назад");
        return;
    }
    if (page!=Page::PAGE_INVENTORY && page!=Page::PAGE_CHEST) return;
    panel.refreshItems(view);
    const bool chest = page==Page::PAGE_CHEST, other = chest && panel.side()==0;
    const auto* list = other ? view.chest.items : view.items;
    if (!texture("INV_BACK.TGA",222,5,394,145)) ui.box(222,5,394,145,0x100C08DFu);
    label(232,10,chest ? (other ? view.chest.name : "Рюкзак") : panel.tabTitle(view),112,GOLD);
    if (!chest && view.hasCategories) {
        std::snprintf(buf,sizeof(buf),"%u / %u",unsigned(panel.tabIndex()+1),unsigned(view.categoryCount));
        ui.text(386,10,buf,GOLD,TEXT,RIGHT);
    }
    const g3::ItemEntry* selected = nullptr;
    int start = 4*(panel.scroll()/Page::CELL_H);
    for (int k=0;k<12;++k) {
        int x=228+k%4*40, y=27+k/4*38;
        const auto* e = u32(start+k)<panel.shownCount() ? &list[panel.shown(start+k)] : nullptr;
        const bool active = e && e->symbol==panel.selected();
        if (active) selected=e;
        const char* slot=active ? "INV_SLOT_HIGHLIGHTED.TGA" :
            (e && (e->flags & g3::ITEMF_EQUIPPED)) ? "INV_SLOT_EQUIPPED.TGA" : "INV_SLOT.TGA";
        if (!texture(slot,x,y,x+38,y+36)) {
            ui.rect(x,y,x+38,y+36,active ? 0x936E36DEu : 0x291F17BAu);
            ui.frame(x,y,x+38,y+36,active ? GOLD : 0x7B674BFFu);
        }
        if (!e) continue;
        ui.icon(x+3,y+2,e->icon,e->tint,2,(e->flags & g3::ITEMF_BLOCKED) ? 128 : 255);
        if (page==Page::PAGE_INVENTORY && gothic && gothic->player() && gothic->world()) {
            if (Item* item = gothic->player()->getItem(e->symbol)) {
                if (gothic->world()->script().dmaIsUnreadDocument(*item)) {
                    if (g3::UiPicture* pic = overlayPicture("READ_DOCS_LABEL.TGA"); pic && pic->loaded())
                        g3::drawUiPicture(ui, *pic, x+2, y+1, x+14, y+9);
                    else
                        ui.rect(x+3,y+2,x+9,y+5,0xFFD060FFu);
                }
            }
        }
        if (e->flags & g3::ITEMF_EQUIPPED) ui.frame(x+2,y+2,x+36,y+34,GREEN);
        if (e->count>1) {
            std::snprintf(buf,sizeof(buf),"%d",e->count);
            ui.text(x+36,y+35-lh,buf,WHITE,TEXT,RIGHT);
        }
    }
    if (selected) {
        ui.box(8,148,392,218,0x100C08DEu);
        label(16,151,selected->name,275,GOLD);
        for (int i=0;i<selected->rowCount && i<g3::ITEM_ROWS;++i) {
            const auto& row=selected->rows[i];
            int x=16+(i/3)*143, y=169+(i%3)*lh;
            label(x,y,row.label,105,row.warn ? RED : WHITE);
            ui.text(x+134,y,row.value,GOLD,TEXT,RIGHT);
        }
        if (view.chest.trade) {
            std::snprintf(buf,sizeof(buf),"Цена: %d     Золото: %d / %d",selected->price,view.chest.gold,view.chest.traderGold);
            ui.text(10,125,buf,GOLD);
        }
    }
    footer(chest ? (view.chest.trade ? "LB / RB  Сторона    A  Торг    X  Стопка    B  Назад" :
                   "LB / RB  Сторона    A  Взять / отдать    X  Взять всё    B  Назад") :
                   "LB / RB  Раздел    A  Действие    X  Слот    Y  Бросить    B  Назад");
}
