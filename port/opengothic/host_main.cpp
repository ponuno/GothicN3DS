// Host harness for the OpenGothic port.
//
// Two modes:
//  1) OpenGothic logic (default / -g <Gothic install dir>): runs the real
//     unmodified Gothic/Resources/GameSession/GameScript/World/Npc code from
//     g3og on top of the port's engine boundary.
//  2) Port renderer from data.pak (--pak <data.pak> [--world N] [--frames N]
//     [--out frame.png]): loads our baked archive through g3::Pak and renders
//     a real frame with the port's software renderer, saved through the port's
//     Tempest::Pixmap PNG writer.
#include "port_engine.h"
#include "pak_vfs.h"
#include "og_runtime.h"
#include "og_ui.h"

#include "audio_host.h"
#include "app.h"
#include "gfx_soft.h"
#include "g3ds/pak.h"

#include "game/gamesession.h"
#include "gothic.h"
#include "world/focus.h"
#include "world/world.h"
#include "world/objects/interactive.h"
#include "world/objects/npc.h"
#include "world/objects/item.h"
#include "game/inventory.h"
#include "graphics/shaders.h"

#include <Tempest/Attachment>
#include <Tempest/Pixmap>

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <memory>
#include <string>
#include <vector>
#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace {

int runDataPak(const char* pakPath, const char* world, int frames, const char* outPath) {
	// Check the archive through the port's Pak reader first (data.pak loading).
	g3::Pak probe;
	if (!probe.open(pakPath)) {
		std::fprintf(stderr, "error: cannot open data.pak: %s\n", pakPath);
		return 1;
	}
	const unsigned entries = probe.count();
	const bool hasScript = probe.find("script/gothic") != nullptr;
	probe.close();

	g3::gfx::init();
	g3::App app;
	if (!app.init(pakPath, world)) {
		std::fprintf(stderr, "error: %s\n", app.error());
		g3::gfx::shutdown();
		return 1;
	}
	for (int i = 0; i < frames; ++i)
		app.update(g3::Input {}, 1.0f / 30.0f);
	app.render();

	const g3::u8* fb = g3::gfx::softFramebuffer();
	Tempest::Pixmap pm(g3::gfx::SCREEN_W, g3::gfx::SCREEN_H, Tempest::TextureFormat::RGBA8);
	const size_t bytes = size_t(g3::gfx::SCREEN_W) * g3::gfx::SCREEN_H * 4;
	std::memcpy(pm.data(), fb, bytes);
	unsigned nonBlack = 0, distinct = 0;
	unsigned colors[16] = {};
	for (size_t i = 0; i < bytes; i += 4) {
		const unsigned rgb = (unsigned(fb[i]) << 16) | (unsigned(fb[i + 1]) << 8) | fb[i + 2];
		if (rgb != 0) ++nonBlack;
		unsigned h = (rgb * 2654435761u) & 15u;
		if (colors[h] == 0) ++distinct;
		if (colors[h] < 16) ++colors[h];
	}
	pm.save(outPath, "png");
	std::printf("data.pak=%s entries=%u script=%s frames=%d frame=%s size=%dx%d nonblack=%u distinctColors=%u\n",
	            pakPath, entries, hasScript ? "yes" : "no", frames, outPath, g3::gfx::SCREEN_W, g3::gfx::SCREEN_H,
	            nonBlack, distinct);
	app.shutdown();
	g3::gfx::shutdown();
	return 0;
}

int runOpengothicHost(int argc, const char** argv, const char* defaultG, bool hasG, std::string world,
                      const char* outPath, const char* vfsSource) {
	std::vector<const char*> args;
	args.reserve(size_t(argc) + 2);
	args.push_back(argv[0]);
	if (!hasG) {
		args.push_back("-g");
		args.push_back(defaultG);
	}
	const char* settingsPath = nullptr;
	const char* bottomPath = nullptr;
	bool openMenu = false;
	bool showStartMenu = false;
	bool startMenuConfirm = false;
	bool uiSelect = false;
	bool uiConfirm = false;
	bool uiDialog = false;
	bool uiContainer = false;
	bool uiChestRoundtrip = false;
	Interactive* containerTarget = nullptr;
	int chestState = 0;
	int chestWait = 0;
	bool uiLock = false;
	bool uiLockAuto = false;
	bool uiTrade = false;
	bool uiTradeTest = false;
	int uiConfirmAt = 3;
	std::string lockTurns;
	int lockNextFrame = 0;
	Npc* tradeTarget = nullptr;
	int tradeChoiceIndex = 0;
	int tradeChoiceCount = 0;
	int tradeState = 0;
	int tradeWait = 0;
	int tradeNextFrame = 0;
	int tradeDowns = 0;
	uint32_t tradeGoldBefore = 0;
	int tradeTry = 0;
	int tapX = -1, tapY = -1;
	for (int i = 1; i < argc; ++i) {
		const char* a = argv[i];
		if (std::strcmp(a, "--settings") == 0 && i + 1 < argc) {
			settingsPath = argv[++i];
			continue;
		}
		if (std::strcmp(a, "--bottom") == 0 && i + 1 < argc) {
			bottomPath = argv[++i];
			continue;
		}
		if (std::strcmp(a, "--frames") == 0 && i + 1 < argc) {
			++i;
			continue;
		}
		if (std::strcmp(a, "--out") == 0 && i + 1 < argc) {
			++i;
			continue;
		}
		if (std::strcmp(a, "--vfs-pak") == 0 && i + 1 < argc) {
			++i;
			continue;
		}
		if (std::strcmp(a, "--ui-select") == 0) {
			uiSelect = true;
			continue;
		}
		if (std::strcmp(a, "--ui-confirm") == 0) {
			uiConfirm = true;
			continue;
		}
		if (std::strcmp(a, "--ui-confirm-at") == 0 && i + 1 < argc) {
			uiConfirm = true;
			uiConfirmAt = std::atoi(argv[++i]);
			continue;
		}
		if (std::strcmp(a, "--ui-dialog") == 0) {
			uiDialog = true;
			continue;
		}
		if (std::strcmp(a, "--ui-container") == 0) {
			uiContainer = true;
			continue;
		}
		if (std::strcmp(a, "--ui-chest-roundtrip") == 0) {
			uiContainer = true;
			uiChestRoundtrip = true;
			continue;
		}
		if (std::strcmp(a, "--ui-lock") == 0) {
			uiLock = true;
			continue;
		}
		if (std::strcmp(a, "--ui-lockauto") == 0) {
			uiLock = true;
			uiLockAuto = true;
			continue;
		}
		if (std::strcmp(a, "--ui-trade") == 0) {
			uiTrade = true;
			continue;
		}
		if (std::strcmp(a, "--ui-trade-test") == 0) {
			uiTrade = true;
			uiTradeTest = true;
			continue;
		}
		if (std::strcmp(a, "--tap") == 0 && i + 2 < argc) {
			tapX = std::atoi(argv[++i]);
			tapY = std::atoi(argv[++i]);
			continue;
		}
		if (std::strcmp(a, "--menu") == 0) {
			openMenu = true;
			continue;
		}
		if (std::strcmp(a, "--start-menu") == 0) {
			showStartMenu = true;
			continue;
		}
		if (std::strcmp(a, "--start-menu-confirm") == 0) {
			showStartMenu = true;
			startMenuConfirm = true;
			continue;
		}
		args.push_back(a);
	}

	g3::HostAudio audio;
	PortEngine::setAudioOut(&audio);
	if (!g3::gfx::init()) {
		std::fprintf(stderr, "error: gfx init failed\n");
		return 1;
	}

	PortEngine::OpenGothicConfig cfg;
	cfg.world = world.empty() ? nullptr : world.c_str();
	cfg.settingsPath = settingsPath;
	cfg.startMenu = showStartMenu;
	cfg.uiPakPath = vfsSource;
	cfg.legacyPakPath = (vfsSource != nullptr && *vfsSource) ? vfsSource : nullptr;
	if (const char* cdir = std::getenv("G3DS_OG_COLLISION_DIR"); cdir != nullptr && *cdir) cfg.collisionDir = cdir;
	cfg.width = 400;
	cfg.height = 240;
	cfg.argc = int(args.size());
	cfg.argv = args.data();
	cfg.tempParent = nullptr;
	PortEngine::OpenGothicRuntime runtime;
	std::string err;
	if (!runtime.start(cfg, &err)) {
		std::fprintf(stderr, "error: %s\n", err.c_str());
		g3::gfx::shutdown();
		return 1;
	}
	if (vfsSource != nullptr && *vfsSource)
		std::printf("data.pak=%s vfs=yes\n", vfsSource);
	std::printf("shaders=real options=%d\n", int(Shaders::options().doShadows));

	auto* session = runtime.session();
	auto* w = runtime.world();
	auto* pl = runtime.player();
	std::printf("world=%s npcs=%u hero=%s\n", w ? std::string(w->name()).c_str() : "(null)",
	            w ? w->npcCount() : 0u, pl ? "yes" : "no");
	if (startMenuConfirm) {
		PortEngine::OpenGothicMenuInput mi;
		mi.confirm = true;
		const auto sr = runtime.startMenuInput(mi);
		std::printf("start-menu confirm result=%d active=%d\n", int(sr), int(runtime.startMenuActive()));
	}

	// Optional multi-frame host smoke test (the 3DS main drives the same
	// tick/render loop continuously).
	int frames = 1;
	for (int i = 1; i + 1 < argc; ++i)
		if (std::strcmp(argv[i], "--frames") == 0) frames = std::atoi(argv[i + 1]);
	Npc* dialogTarget = nullptr;
	for (int i = 1; i < frames; ++i) {
		w = runtime.world();
		pl = runtime.player();
		PortEngine::OpenGothicInput tickIn {};
		if (i == 2 && uiDialog && w && pl) {
			for (uint32_t n = 0; n < w->npcCount(); ++n) {
				Npc* npc = w->npcById(n);
				if (!npc || npc == pl || npc->isPlayer() || npc->isMonster() || npc->isDown()) continue;
				if (npc->displayName().empty()) continue;
				if (npc->hasPerc(PERC_ASSESSTALK)) { dialogTarget = npc; break; }
			}
			if (dialogTarget) {
				const Tempest::Vec3 p = dialogTarget->position();
				pl->setPosition(Tempest::Vec3(p.x + 45.0f, p.y, p.z + 45.0f));
				Tempest::Vec3 dp;
				dp.x = p.x - pl->position().x;
				dp.y = 0.0f;
				dp.z = p.z - pl->position().z;
				pl->setDirection(dp);
				dialogTarget->startDialog(*pl);
				std::printf("dialog target=%.*s npc=%u talk=1\n", int(dialogTarget->displayName().size()),
				            dialogTarget->displayName().data(), unsigned(w->npcId(dialogTarget)));
			} else {
				std::printf("dialog target=none\n");
			}
		}
		if (i == 2 && (uiContainer || uiLock) && w && pl && runtime.ui()) {
			Interactive* cand = nullptr;
			for (uint32_t n = 0;; ++n) {
				Interactive* it = w->mobsiById(n);
				if (!it) break;
				if (!it->isContainer()) continue;
				if (uiLock) {
					if (it->isCracked() || it->pickLockCode().empty()) continue;
				} else {
					if (it->inventory().isEmpty() || !it->isAvailable()) continue;
					it->setAsCracked(true);
				}
				if (!it->isAvailable()) continue;
				cand = it;
				break;
			}
			if (cand) {
				if (uiLock) {
					const uint32_t pid = w->script().lockPickId();
					if (pid != 0xFFFFFFFFu && pl->inventory().itemCount(pid) == 0) pl->addItem(pid, 5);
					for (char c : cand->pickLockCode())
						if (c == 'l' || c == 'L' || c == 'r' || c == 'R') lockTurns.push_back((c == 'r' || c == 'R') ? 'R' : 'L');
					lockNextFrame = 4;
				}
				const Tempest::Vec3 p = cand->nearestPoint(*pl);
				pl->setPosition(p);
				Focus f(*cand);
				runtime.ui()->handleFocusAction(Gothic::inst(), f);
				containerTarget = cand;
				std::printf("container target=%.*s locked=%d combo=%.*s page=%u heroAttached=%d\n",
				            int(cand->displayName().size()), cand->displayName().data(),
				            cand->needToLockpick(*pl) ? 1 : 0, int(cand->pickLockCode().size()),
				            cand->pickLockCode().data(), unsigned(runtime.uiPage()), pl->interactive() == cand ? 1 : 0);
			} else {
				std::printf("container target=none\n");
			}
		}
		if (i == 2 && uiTrade && w && pl) {
			for (uint32_t n = 0; n < w->npcCount(); ++n) {
				Npc* npc = w->npcById(n);
				if (!npc || npc == pl || npc->isPlayer() || npc->isMonster() || npc->isDown()) continue;
				if (npc->displayName().empty() || !npc->hasPerc(PERC_ASSESSTALK)) continue;
				std::vector<uint32_t> none;
				auto a = npc->dialogChoices(*pl, none, true);
				auto b = npc->dialogChoices(*pl, none, false);
				if (a.size() != b.size()) continue;
				int idx = -1;
				for (size_t k = 0; k < b.size(); ++k) if (b[k].isTrade) { idx = int(k); break; }
				if (idx < 0) continue;
				tradeTarget = npc;
				tradeChoiceIndex = idx;
				tradeChoiceCount = int(b.size());
				const Tempest::Vec3 p = npc->position();
				pl->setPosition(Tempest::Vec3(p.x + 45.0f, p.y, p.z + 45.0f));
				Tempest::Vec3 dp;
				dp.x = p.x - pl->position().x;
				dp.y = 0.0f;
				dp.z = p.z - pl->position().z;
				pl->setDirection(dp);
				npc->startDialog(*pl);
				std::printf("trade target=%.*s npc=%u idx=%d count=%d title=%.*s\n", int(npc->displayName().size()),
				            npc->displayName().data(), unsigned(w->npcId(npc)), idx, int(b.size()),
				            int(b[size_t(idx)].title.size()), b[size_t(idx)].title.data());
				break;
			}
			if (!tradeTarget) std::printf("trade target=none\n");
		}
		if (uiTrade && tradeTarget) {
			const auto heroGold = [&]() { return pl ? unsigned(pl->inventory().goldCount()) : 0u; };
			const auto traderGold = [&]() { return tradeTarget ? unsigned(tradeTarget->inventory().goldCount()) : 0u; };
			if (tradeState == 0) {
				if (runtime.uiPage() == 6) {
					if (uiTradeTest && w) {
						const auto* gs = w->script().goldId();
						const size_t gid = gs ? gs->index() : size_t(-1);
						if (gid != size_t(-1)) {
							if (pl->inventory().goldCount() < 5000) pl->addItem(gid, 5000 - pl->inventory().goldCount());
							if (tradeTarget->inventory().goldCount() < 5000) tradeTarget->addItem(gid, 5000 - tradeTarget->inventory().goldCount());
						}
						std::printf("trade-test ready heroGold=%u traderGold=%u\n", heroGold(), traderGold());
					}
					tradeState = 1;
					tradeWait = 12;
				}
			} else if (tradeState == 1) {
				if (tradeWait > 0) {
					--tradeWait;
				} else if (i >= tradeNextFrame) {
					if (tradeDowns < tradeChoiceIndex) {
						tickIn.panel.down = true;
						++tradeDowns;
						tradeNextFrame = i + 2;
					} else if (!tickIn.panel.confirm) {
						tickIn.panel.confirm = true;
						tradeState = 2;
						std::printf("trade confirm index=%d frame=%d heroGold=%u traderGold=%u\n", tradeChoiceIndex, i, heroGold(), traderGold());
					}
				}
			} else if (uiTradeTest) {
				if (tradeState == 2) {
					if (runtime.uiPage() == 4 && runtime.ui() && runtime.ui()->trading()) {
						std::printf("trade-test open heroGold=%u traderGold=%u\n", heroGold(), traderGold());
						tradeState = 3;
						tradeWait = 3;
					}
				} else if (tradeState == 3) {
					if (tradeWait > 0) --tradeWait;
					else {
						tradeGoldBefore = heroGold();
						tickIn.panel.confirm = true;
						tradeState = 4;
						tradeWait = 3;
						std::printf("trade-test buy input frame=%d gold=%u\n", i, tradeGoldBefore);
					}
				} else if (tradeState == 4) {
					if (tradeWait > 0) --tradeWait;
					else {
						const int32_t dHero = int32_t(heroGold()) - int32_t(tradeGoldBefore);
						const int32_t dTrader = int32_t(traderGold());
						std::printf("trade-test after buy heroGold=%u traderGold=%u deltaHero=%d\n", heroGold(), traderGold(), int(dHero));
						(void)dTrader;
						tickIn.panel.nextTab = true;
						tradeState = 5;
						tradeWait = 3;
						std::printf("trade-test switch to pack frame=%d\n", i);
					}
				} else if (tradeState == 5) {
					if (tradeWait > 0) --tradeWait;
					else {
						tradeGoldBefore = heroGold();
						tickIn.panel.confirm = true;
						tradeState = 6;
						tradeWait = 2;
						std::printf("trade-test sell try=%d frame=%d gold=%u\n", tradeTry, i, tradeGoldBefore);
					}
				} else if (tradeState == 6) {
					if (tradeWait > 0) --tradeWait;
					else {
						const int32_t dHero = int32_t(heroGold()) - int32_t(tradeGoldBefore);
						if (dHero > 0) {
							std::printf("trade-test after sell heroGold=%u traderGold=%u deltaHero=%d try=%d\n", heroGold(), traderGold(), int(dHero), tradeTry);
							tradeState = 7;
						} else if (tradeTry < 11) {
							++tradeTry;
							tickIn.panel.right = true;
							tradeState = 5;
							tradeWait = 2;
						} else {
							std::printf("trade-test sell failed heroGold=%u traderGold=%u\n", heroGold(), traderGold());
							tradeState = 7;
						}
					}
				}
			}
		}
		if (uiChestRoundtrip && containerTarget) {
			const auto chestCount = [&]() {
				uint64_t n = 0;
				auto it = containerTarget->inventory().iterator(Inventory::T_Inventory);
				for (; it.isValid(); ++it) n += it.count();
				return n;
			};
			if (chestState == 0) {
				if (runtime.uiPage() == 4) { chestState = 1; chestWait = 6; }
			} else if (chestState == 1) {
				if (chestWait > 0) --chestWait;
				else {
					std::printf("chest-test take-all input chest=%llu frame=%d\n", (unsigned long long)chestCount(), i);
					tickIn.panel.assign = true;
					chestState = 2;
					chestWait = 4;
				}
			} else if (chestState == 2) {
				if (chestWait > 0) --chestWait;
				else {
					std::printf("chest-test after take-all chest=%llu frame=%d\n", (unsigned long long)chestCount(), i);
					tickIn.panel.nextTab = true;
					chestState = 3;
					chestWait = 4;
				}
			} else if (chestState == 3) {
				if (chestWait > 0) --chestWait;
				else {
					std::printf("chest-test put input page=%u frame=%d\n", unsigned(runtime.uiPage()), i);
					tickIn.panel.confirm = true;
					chestState = 4;
					chestWait = 4;
				}
			} else if (chestState == 4) {
				if (chestWait > 0) --chestWait;
				else {
					std::printf("chest-test after put chest=%llu page=%u frame=%d\n", (unsigned long long)chestCount(),
					            unsigned(runtime.uiPage()), i);
					chestState = 5;
				}
			}
		}
		if (uiLockAuto && !lockTurns.empty() && i >= lockNextFrame) {
			const size_t idx = size_t((i - 4) / 2);
			if (idx < lockTurns.size()) {
				const char c = lockTurns[idx];
				if (c == 'R') tickIn.panel.right = true; else tickIn.panel.left = true;
				lockNextFrame = i + 2;
			}
		}
		if (uiSelect && i == 1) tickIn.panel.select = true;
		if (uiConfirm && i == uiConfirmAt) tickIn.panel.confirm = true;
		if (tapX >= 0 && (i == 1 || i == 2)) {
			tickIn.panel.touching = (i == 1);
			tickIn.panel.touchX = tapX;
			tickIn.panel.touchY = tapY;
		}
		runtime.tick(33, tickIn);
	}
	if (runtime.ui()) std::printf("ui viewVersion=%u page=%u open=%s\n", unsigned(runtime.ui()->viewVersion()),
	                              unsigned(runtime.ui()->page()), runtime.ui()->pageOpen() ? "yes" : "no");
	if (openMenu) runtime.openMenu();
	const auto& cfgSettings = runtime.settings();
	std::printf("settings=%s draw=%um objects=%u npc=%u antialias=%u stereo=%u wide=%u menu=%s\n",
	            settingsPath ? settingsPath : "(defaults)", unsigned(cfgSettings.drawMetres), unsigned(cfgSettings.objects),
	            unsigned(cfgSettings.npcDistance), unsigned(cfgSettings.antialias), unsigned(cfgSettings.stereo),
	            unsigned(cfgSettings.wideScreen() ? 1 : 0), openMenu ? "open" : "closed");

	if (bottomPath != nullptr && *bottomPath) {
		runtime.updateBottomScreen();
		if (const g3::Canvas* canvas = runtime.bottomCanvas()) {
			Tempest::Pixmap bm(g3::Canvas::W, g3::Canvas::H, Tempest::TextureFormat::RGBA8);
			g3::u8* dst = static_cast<g3::u8*>(bm.data());
			unsigned nonBlack = 0;
			for (int y = 0; y < g3::Canvas::H; ++y)
				for (int x = 0; x < g3::Canvas::W; ++x) {
					const g3::u16 c = canvas->pixel(x, y);
					const unsigned r = ((c >> 11) & 31) * 255 / 31;
					const unsigned g = ((c >> 5) & 63) * 255 / 63;
					const unsigned b = (c & 31) * 255 / 31;
					g3::u8* p = dst + (size_t(y) * g3::Canvas::W + size_t(x)) * 4;
					p[0] = g3::u8(r); p[1] = g3::u8(g); p[2] = g3::u8(b); p[3] = 255;
					if (c) ++nonBlack;
				}
			bm.save(bottomPath, "png");
			std::printf("bottom=%s size=%dx%d page=%u open=%s nonblack=%u\n", bottomPath, g3::Canvas::W,
			            g3::Canvas::H, unsigned(runtime.uiPage()), runtime.uiPageOpen() ? "yes" : "no", nonBlack);
		} else {
			std::printf("bottom=%s (no canvas)\n", bottomPath);
		}
	}
	if (outPath && *outPath && session != nullptr && session->view() != nullptr) {
		if (!runtime.render(0)) {
			std::fprintf(stderr, "error: port renderer produced no frame\n");
			runtime.stop();
			g3::gfx::shutdown();
			return 3;
		}
		const g3::u8* fb = g3::gfx::softFramebuffer();
		Tempest::Pixmap frame(g3::gfx::SCREEN_W, g3::gfx::SCREEN_H, Tempest::TextureFormat::RGBA8);
		const size_t bytes = size_t(g3::gfx::SCREEN_W) * g3::gfx::SCREEN_H * 4;
		std::memcpy(frame.data(), fb, bytes);
		unsigned nonBlack = 0, distinctBuckets = 0;
		unsigned buckets[256] = {};
		for (size_t i = 0; i + 3 < bytes; i += 4) {
			if (fb[i] || fb[i + 1] || fb[i + 2]) ++nonBlack;
			const unsigned rgb = (unsigned(fb[i]) << 16) | (unsigned(fb[i + 1]) << 8) | fb[i + 2];
			const unsigned h = (rgb * 2654435761u) & 255u;
			if (buckets[h] == 0) ++distinctBuckets;
			if (buckets[h] < 256) ++buckets[h];
		}
		const auto rs = PortEngine::renderStats();
		const auto os = g3::gfx::ogStats();
		const auto ss = g3::gfx::softStats();
		frame.save(outPath, "png");
		std::printf("renderer=port frame=%s size=%ux%u nonblack=%u distinctColors=%u\n",
		            outPath, g3::gfx::SCREEN_W, g3::gfx::SCREEN_H, nonBlack, distinctBuckets);
		std::printf("raster=soft clusters=%llu/%llu batches=%u tris=%llu submitted=%u clipped=%u backface=%u rasterised=%u pixelsWritten=%u\n",
		            (unsigned long long)rs.visibleClusters, (unsigned long long)rs.visibilityClusters,
		            unsigned(os.batches), (unsigned long long)rs.sceneTriangles, ss.trianglesSubmitted,
		            ss.trianglesClipped, ss.trianglesBackface, ss.trianglesRasterised, ss.pixelsWritten);
		if (!runtime.startMenuActive() &&
		    (rs.visibleClusters == 0 || rs.sceneTriangles == 0 || nonBlack == 0 || distinctBuckets < 8)) {
			std::fprintf(stderr, "error: port renderer produced no rasterized geometry\n");
			runtime.stop();
			g3::gfx::shutdown();
			return 3;
		}
	}
	runtime.stop();
	g3::gfx::shutdown();
	return 0;
}

int materializeCache(const char* pak, const char* parent) {
	if (pak == nullptr || parent == nullptr) {
		std::fprintf(stderr, "usage: g3ds-og-host --materialize-cache <data.pak> <parent-dir>\n");
		return 2;
	}
	uint32_t vfsEntries = 0;
	if (!PortEngine::dataPakHasVfs(pak, &vfsEntries)) {
		std::fprintf(stderr, "error: data.pak has no OpenGothic vfs/ tree: %s\n", pak);
		return 1;
	}
	const std::string fingerprint = PortEngine::dataPakFingerprint(pak);
	if (fingerprint.empty()) {
		std::fprintf(stderr, "error: cannot fingerprint %s\n", pak);
		return 1;
	}
	namespace fs = std::filesystem;
	std::error_code ec;
	const fs::path dir = fs::path(parent) / ("g3og-" + fingerprint);
	fs::remove_all(dir, ec);
	ec.clear();
	fs::create_directories(dir, ec);
	if (ec) {
		std::fprintf(stderr, "error: cannot create %s: %s\n", dir.string().c_str(), ec.message().c_str());
		return 1;
	}
	const std::string root = dir.string();
	PortEngine::PakVfsStats st;
	std::string err;
	auto step = [&](const char* what, bool ok) {
		if (!ok) {
			std::fprintf(stderr, "error: cannot materialize %s: %s\n", what, err.c_str());
			return false;
		}
		std::printf("%s: entries=%u bytes=%llu\n", what, st.entries, (unsigned long long)st.bytes);
		return true;
	};
	if (!step("vfs", PortEngine::materializeDataPakVfs(pak, root, &st, &err))) return 1;
	err.clear();
	if (!step("textures", PortEngine::materializeBakedTextures(pak, root, &st, &err))) return 1;
	err.clear();
	if (!step("scripts", PortEngine::materializeBakedScripts(pak, root, &st, &err))) return 1;
	err.clear();
	if (!step("models", PortEngine::materializeBakedModels(pak, root, &st, &err))) return 1;
	err.clear();
	if (!step("worlds", PortEngine::materializeBakedWorlds(pak, root, &st, &err))) return 1;
	std::ofstream ok(dir / ".ok", std::ios::binary | std::ios::trunc);
	ok << "g3og vfs cache\n";
	ok.close();
	if (!ok) {
		std::fprintf(stderr, "error: cannot write marker\n");
		return 1;
	}
	std::printf("materialized %s (vfs_entries=%u fingerprint=%s)\n", root.c_str(), vfsEntries,
	            fingerprint.c_str());
	return 0;
}

} // namespace

int main(int argc, const char** argv) {
	if (argc >= 4 && std::strcmp(argv[1], "--materialize-cache") == 0)
		return materializeCache(argv[2], argv[3]);
	const char* pakPath = nullptr;
	const char* ogPak = nullptr;
	const char* vfsPak = nullptr;
	const char* pakWorld = nullptr;
	const char* outPath = "og_frame.png";
	int frames = 1;

	for (int i = 1; i < argc; ++i) {
		if (std::strcmp(argv[i], "--pak") == 0 && i + 1 < argc) pakPath = argv[++i];
		else if (std::strcmp(argv[i], "--og-pak") == 0 && i + 1 < argc) ogPak = argv[++i];
		else if (std::strcmp(argv[i], "--vfs-pak") == 0 && i + 1 < argc) vfsPak = argv[++i];
		else if (std::strcmp(argv[i], "--world") == 0 && i + 1 < argc) pakWorld = argv[++i];
		else if (std::strcmp(argv[i], "--out") == 0 && i + 1 < argc) outPath = argv[++i];
		else if (std::strcmp(argv[i], "--frames") == 0 && i + 1 < argc) frames = std::atoi(argv[++i]);
	}
	if (pakPath != nullptr) return runDataPak(pakPath, pakWorld, frames > 0 ? frames : 1, outPath);

	if (ogPak != nullptr) {
		uint32_t vfsEntries = 0;
		if (!PortEngine::dataPakHasVfs(ogPak, &vfsEntries)) {
			std::fprintf(stderr, "error: data.pak has no OpenGothic vfs/ tree: %s\n", ogPak);
			return 1;
		}
		const std::string tmpDir = PortEngine::makeUniqueTempDir("vfs");
		PortEngine::PakVfsStats st;
		std::string err;
		if (!PortEngine::materializeDataPakVfs(ogPak, tmpDir, &st, &err)) {
			std::fprintf(stderr, "error: cannot mount data.pak VFS: %s\n", err.c_str());
			PortEngine::removeDirTree(tmpDir);
			return 1;
		}
		PortEngine::PakVfsStats texStats, scriptStats, worldStats, modelStats;
		auto warnBaked = [](const char* what, bool ok, const std::string& err) {
			if (!ok && !err.empty()) std::fprintf(stderr, "warning: baked %s not materialized: %s\n", what, err.c_str());
		};
		std::string bakeErr;
		warnBaked("textures", PortEngine::materializeBakedTextures(ogPak, tmpDir, &texStats, &bakeErr), bakeErr);
		bakeErr.clear();
		warnBaked("scripts", PortEngine::materializeBakedScripts(ogPak, tmpDir, &scriptStats, &bakeErr), bakeErr);
		bakeErr.clear();
		warnBaked("models", PortEngine::materializeBakedModels(ogPak, tmpDir, &modelStats, &bakeErr), bakeErr);
		bakeErr.clear();
		warnBaked("worlds", PortEngine::materializeBakedWorlds(ogPak, tmpDir, &worldStats, &bakeErr), bakeErr);
		std::printf("data.pak=%s vfs_entries=%u vfs_bytes=%llu baked_textures=%u baked_scripts=%u baked_models=%u baked_worlds=%u vfs_root=%s\n",
		            ogPak, st.entries, (unsigned long long)st.bytes, texStats.entries, scriptStats.entries,
		            modelStats.entries, worldStats.entries, tmpDir.c_str());
		std::string worldArg;
		for (int i = 1; i + 1 < argc; ++i)
			if (std::strcmp(argv[i], "-w") == 0) worldArg = argv[i + 1];
		if (worldArg.empty() && pakWorld != nullptr) worldArg = pakWorld;
		std::vector<std::string> childArgs;
#ifdef _WIN32
		childArgs.push_back(_pgmptr);
#else
		childArgs.push_back(argv[0]);
#endif
		childArgs.push_back("-g");
		childArgs.push_back(tmpDir);
		if (!worldArg.empty()) {
			childArgs.push_back("-w");
			childArgs.push_back(worldArg);
		}
		childArgs.push_back("--out");
		childArgs.push_back(outPath);
		if (frames > 1) {
			childArgs.push_back("--frames");
			childArgs.push_back(std::to_string(frames));
		}
		childArgs.push_back("--vfs-pak");
		childArgs.push_back(ogPak ? ogPak : "");
		int code = 1;
#ifdef _WIN32
		std::string command;
		for (const std::string& a : childArgs) {
			if (!command.empty()) command += " ";
			command += "\"";
			for (char c : a) {
				if (c == '"') command += '\\';
				command += c;
			}
			command += "\"";
		}
		STARTUPINFOA si {};
		si.cb = sizeof(si);
		PROCESS_INFORMATION pi {};
		if (CreateProcessA(nullptr, command.data(), nullptr, nullptr, FALSE, 0, nullptr, nullptr, &si, &pi)) {
			WaitForSingleObject(pi.hProcess, INFINITE);
			DWORD exitCode = 1;
			GetExitCodeProcess(pi.hProcess, &exitCode);
			code = int(exitCode);
			CloseHandle(pi.hThread);
			CloseHandle(pi.hProcess);
		} else {
			std::fprintf(stderr, "error: cannot launch data.pak VFS child process\n");
		}
#else
		std::vector<const char*> cargs;
		for (const std::string& a : childArgs) cargs.push_back(a.c_str());
		code = runOpengothicHost(int(cargs.size()), cargs.data(), tmpDir.c_str(), true, worldArg, outPath, ogPak);
#endif
		PortEngine::removeDirTree(tmpDir);
		return code;
	}

	// OpenGothic logic mode: look for a Gothic installation when -g was not passed.
	bool hasG = false;
	for (int i = 1; i < argc; ++i)
		if (std::strcmp(argv[i], "-g") == 0) hasG = true;

	std::string defaultG;
	if (!hasG) {
		const char* env = std::getenv("GOTHIC_DIR");
		if (env && *env) defaultG = env;
		if (defaultG.empty()) {
			const char* candidates[] = {
			    "C:/Program Files (x86)/Steam/steamapps/common/Gothic",
			    "C:/GOG Games/Gothic",
			    "/mnt/c/Program Files (x86)/Steam/steamapps/common/Gothic",
			};
			for (const char* p : candidates) {
				std::string probe = std::string(p) + "/_work/Data/Scripts/_compiled/GOTHIC.DAT";
				std::ifstream f(probe, std::ios::binary);
				if (f.good() || std::filesystem::exists(p)) { defaultG = p; break; }
			}
		}
		if (defaultG.empty()) {
			std::puts("SKIP: Gothic installation not found (pass -g <dir> or set GOTHIC_DIR)");
			return 0;
		}
#ifdef _WIN32
		// OpenGothic's CommandLine reads the native wide command line, not
		// argv; re-launch once with an explicit quoted -g argument on Windows.
		std::string command = "\"";
		command += _pgmptr;
		command += "\" -g \"";
		command += defaultG;
		command += "\"";
		for (int i = 1; i < argc; ++i) {
			command += " \"";
			command += argv[i];
			command += "\"";
		}
		STARTUPINFOA si {};
		si.cb = sizeof(si);
		PROCESS_INFORMATION pi {};
		if (!CreateProcessA(nullptr, command.data(), nullptr, nullptr, FALSE, 0, nullptr, nullptr, &si, &pi))
			return 1;
		WaitForSingleObject(pi.hProcess, INFINITE);
		DWORD code = 1;
		GetExitCodeProcess(pi.hProcess, &code);
		CloseHandle(pi.hThread);
		CloseHandle(pi.hProcess);
		return int(code);
#endif
	}

	std::string world;
	for (int i = 1; i + 1 < argc; ++i)
		if (std::strcmp(argv[i], "-w") == 0) world = argv[i + 1];
	std::string ogOut = "og_world.png";
	for (int i = 1; i + 1 < argc; ++i)
		if (std::strcmp(argv[i], "--out") == 0) ogOut = argv[i + 1];
	if (world.empty() && pakWorld != nullptr) world = pakWorld;
	return runOpengothicHost(argc, argv, defaultG.c_str(), hasG, world, ogOut.c_str(), vfsPak);
}
