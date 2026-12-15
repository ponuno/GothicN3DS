#include "og_runtime.h"
#include "port_engine.h"
#include "pak_vfs.h"
#include "gfx.h"

#include "camera.h"
#include "commandline.h"
#include "gamemusic.h"
#include "game/gamesession.h"
#include "gothic.h"
#include "graphics/renderer.h"
#include "graphics/shaders.h"
#include "resources.h"
#include "world/objects/npc.h"
#include "world/world.h"

#include <Tempest/Attachment>
#include <Tempest/CommandBuffer>
#include <Tempest/Device>
#include <Tempest/Encoder>
#include <Tempest/Matrix4x4>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <exception>
#include <memory>
#include <string>
#include <vector>

#ifdef __3DS__
#include <pthread.h>
// newlib has no pthread_setname_np; OpenGothic's Workers only uses it for
// debugger-visible thread names. The declaration is in compat/og_3ds_compat.h.
extern "C" int pthread_setname_np(pthread_t, const char*) { return 0; }
#endif

namespace PortEngine {

struct OpenGothicRuntime::Impl {
	std::string tempDir;
	bool ownsTempDir = false;
	std::string root;

	std::vector<std::string> ownedArgs;
	std::vector<const char*> argv;
	std::unique_ptr<CommandLine> cmd;

	Tempest::Device* device = nullptr;
	std::unique_ptr<Resources> resources;
	std::unique_ptr<Shaders> shaders;
	std::unique_ptr<Gothic> gothic;
	std::unique_ptr<GameMusic> music;
	std::unique_ptr<Renderer> renderer;
	Tempest::Attachment target;
	uint32_t width = 400, height = 240;
	bool active = false;
	std::string cachedWorld;
	uint32_t cachedNpcs = 0;
	bool cachedHero = false;

	void refreshWorldInfo() {
		cachedWorld.clear();
		cachedNpcs = 0;
		cachedHero = false;
		if (!gothic) return;
		if (World* w = gothic->world()) {
			cachedWorld = std::string(w->name());
			cachedNpcs = w->npcCount();
		}
		cachedHero = gothic->player() != nullptr;
	}

	void resetObjects() {
		renderer.reset();
		target = Tempest::Attachment();
		// GameSession lives inside Gothic (Gothic::setGame): release it while
		// Gothic::instance is still valid (session/world destructors use it).
		music.reset();
		if (gothic) gothic->clearGame();
		gothic.reset();
		shaders.reset();
		resources.reset();
		cmd.reset();
		device = nullptr;
	}
};

OpenGothicRuntime::OpenGothicRuntime() : impl_(new Impl()) {}
OpenGothicRuntime::~OpenGothicRuntime() {
	stop();
	delete impl_;
}

bool OpenGothicRuntime::start(const OpenGothicConfig& cfg, std::string* error) {
	auto fail = [&](const std::string& msg) {
		if (error) *error = msg;
		stop();
		return false;
	};
	if (impl_->active) stop();
	*impl_ = Impl();
	impl_->width = std::max(1u, cfg.width);
	impl_->height = std::max(1u, cfg.height);

	try {
		std::string root;
		if (cfg.pakPath != nullptr && *cfg.pakPath) {
			uint32_t vfsEntries = 0;
			if (!dataPakHasVfs(cfg.pakPath, &vfsEntries))
				return fail(std::string("data.pak has no OpenGothic vfs/ tree: ") + cfg.pakPath);
			impl_->tempDir = makeUniqueTempDir("vfs", cfg.tempParent);
			impl_->ownsTempDir = !impl_->tempDir.empty();
			root = impl_->tempDir;
			impl_->root = root;
			PakVfsStats st;
			std::string err;
			if (!materializeDataPakVfs(cfg.pakPath, root, &st, &err)) return fail(err);
			if (!materializeBakedTextures(cfg.pakPath, root, nullptr, &err)) return fail(err);
			if (!materializeBakedScripts(cfg.pakPath, root, nullptr, &err)) return fail(err);
			if (!materializeBakedModels(cfg.pakPath, root, nullptr, &err)) return fail(err);
			if (!materializeBakedWorlds(cfg.pakPath, root, nullptr, &err)) return fail(err);
		} else if (cfg.vfsRoot != nullptr && *cfg.vfsRoot) {
			root = cfg.vfsRoot;
			impl_->root = root;
		} else if (cfg.argc > 1 && cfg.argv != nullptr) {
			// Explicit CommandLine arguments may carry "-g <root>" themselves.
			for (int i = 1; i + 1 < cfg.argc; ++i)
				if (std::strcmp(cfg.argv[i], "-g") == 0) root = cfg.argv[i + 1];
			if (root.empty()) return fail("OpenGothic runtime arguments have no -g <root>");
			impl_->root = root;
		} else {
			return fail("OpenGothic runtime needs a data.pak or a materialized VFS root");
		}

		if (cfg.argc > 1 && cfg.argv != nullptr) {
			impl_->argv.reserve(size_t(cfg.argc));
			for (int i = 0; i < cfg.argc; ++i) impl_->argv.push_back(cfg.argv[i]);
		} else {
			impl_->ownedArgs.push_back("gothic3ds");
			impl_->ownedArgs.push_back("-g");
			impl_->ownedArgs.push_back(root);
			if (cfg.forceG1) impl_->ownedArgs.push_back("-g1");
			if (cfg.world != nullptr && *cfg.world) {
				impl_->ownedArgs.push_back("-w");
				impl_->ownedArgs.push_back(cfg.world);
			}
			impl_->argv.reserve(impl_->ownedArgs.size());
			for (const std::string& a : impl_->ownedArgs) impl_->argv.push_back(a.c_str());
		}

		impl_->cmd = std::make_unique<CommandLine>(int(impl_->argv.size()), impl_->argv.data());
		impl_->device = &PortEngine::device();
		impl_->resources = std::make_unique<Resources>(*impl_->device);
		impl_->shaders = std::make_unique<Shaders>();
		impl_->shaders->waitCompiler();
		impl_->gothic = std::make_unique<Gothic>();
		impl_->gothic->setupGlobalScripts();
		impl_->music = std::make_unique<GameMusic>();

		std::string worldName = cfg.world != nullptr && *cfg.world ? std::string(cfg.world)
		                                                           : std::string(impl_->gothic->defaultWorld());
		auto session = std::make_unique<GameSession>(worldName);
		session->camera().setViewport(impl_->width, impl_->height);
		impl_->gothic->setGame(std::move(session));

		impl_->renderer = std::make_unique<Renderer>();
		impl_->target = impl_->device->attachment(Tempest::TextureFormat::RGBA8, impl_->width, impl_->height, false);
		impl_->refreshWorldInfo();
		impl_->active = true;
		return true;
	} catch (const std::exception& e) {
		return fail(std::string("OpenGothic runtime: ") + e.what());
	} catch (...) {
		return fail("OpenGothic runtime: unknown startup error");
	}
}

void OpenGothicRuntime::stop() {
	if (!impl_) return;
	impl_->resetObjects();
	if (impl_->ownsTempDir && !impl_->tempDir.empty()) removeDirTree(impl_->tempDir);
	impl_->tempDir.clear();
	impl_->ownsTempDir = false;
	impl_->root.clear();
	impl_->argv.clear();
	impl_->ownedArgs.clear();
	impl_->active = false;
}

bool OpenGothicRuntime::active() const { return impl_ && impl_->active && impl_->gothic != nullptr; }

Tempest::Device& OpenGothicRuntime::device() { return PortEngine::device(); }
Tempest::Attachment* OpenGothicRuntime::target() { return impl_ && impl_->active ? &impl_->target : nullptr; }
const std::string& OpenGothicRuntime::rootPath() const { return impl_->root; }

GameSession* OpenGothicRuntime::session() {
	return impl_ && impl_->gothic ? impl_->gothic->gameSession() : nullptr;
}
World* OpenGothicRuntime::world() { return impl_ && impl_->gothic ? impl_->gothic->world() : nullptr; }
Npc* OpenGothicRuntime::player() { return impl_ && impl_->gothic ? impl_->gothic->player() : nullptr; }
Camera* OpenGothicRuntime::camera() { return impl_ && impl_->gothic ? impl_->gothic->camera() : nullptr; }
const std::string& OpenGothicRuntime::worldName() const { return impl_->cachedWorld; }
uint32_t OpenGothicRuntime::npcCount() const { return impl_->cachedNpcs; }
bool OpenGothicRuntime::hasPlayer() const { return impl_->cachedHero; }

void OpenGothicRuntime::tick(uint32_t dtMs, const OpenGothicInput& input) {
	if (!active()) return;
	Gothic& g = *impl_->gothic;

	// Finish an asynchronous load/save before touching the session, as the
	// original MainWindow::tick does.
	const Gothic::LoadState load = g.checkLoading();
	if (load == Gothic::LoadState::Finalize || load == Gothic::LoadState::FailedLoad ||
	    load == Gothic::LoadState::FailedSave) {
		g.finishLoading();
		impl_->refreshWorldInfo();
	} else if (load != Gothic::LoadState::Idle) {
		return;
	}

	uint64_t dt = dtMs;
	if (dt > 50) dt = 50;
	if (!g.isPause()) {
		g.tick(dt);
		g.tickGlobalSounds();
		g.updateAnimation(dt);
	}

	Camera* cam = g.camera();
	if (cam == nullptr || cam->isCutscene()) return;
	if (Npc* pl = g.player()) {
		if (!cam->isFree()) {
			auto spin = cam->spin();
			if (pl->interactive() == nullptr && !pl->isDown()) spin.y = pl->rotation();
			if (pl->isDive() && !cam->isMarvin()) spin.x = -pl->rotationY();
			cam->setSpin(spin);
			cam->setTarget(pl->cameraBone(cam->isFirstPerson()));
		}
	}
	const float dtF = float(dt) / 1000.0f;
	if (input.lookX != 0.0f || input.lookY != 0.0f) {
		constexpr float lookSpeed = 180.0f;
		cam->onRotateMouse({input.lookY * lookSpeed * dtF, -input.lookX * lookSpeed * dtF});
	}
	if (cam->isFree()) {
		const uint64_t moveDt = uint64_t(dt);
		if (input.moveY > 0.25f) cam->moveForward(moveDt);
		else if (input.moveY < -0.25f) cam->moveBack(moveDt);
		if (input.moveX > 0.25f) cam->moveRight(moveDt);
		else if (input.moveX < -0.25f) cam->moveLeft(moveDt);
	}
	cam->tick(dt);
	if (GameSession* s = session(); s != nullptr) s->updateListenerPos(cam->listenerPosition());
}

bool OpenGothicRuntime::render(uint8_t frameId) {
	if (!active()) return false;
	WorldView* wview = impl_->gothic->worldView();
	Camera* cam = impl_->gothic->camera();
	GameSession* session = impl_->gothic->gameSession();
	if (wview == nullptr || cam == nullptr || session == nullptr) return false;
	if (!impl_->renderer) impl_->renderer = std::make_unique<Renderer>();
	if (impl_->target.isEmpty())
		impl_->target = impl_->device->attachment(Tempest::TextureFormat::RGBA8, impl_->width, impl_->height, false);

	// gfx_c3d / gfx_soft expect an active port frame for the og* bridge.
	g3::gfx::FrameDesc fd {};
	fd.eye = {cam->originLwc().x, cam->originLwc().y, cam->originLwc().z};
	fd.view = g3::identity();
	fd.fovY = 1.0f;
	fd.zNear = cam->zNear();
	fd.zFar = cam->zFar();
	fd.fogStart = 0.0f;
	fd.fogEnd = 0.0f;
	fd.dayLight[0] = fd.dayLight[1] = fd.dayLight[2] = 1.0f;
	g3::gfx::frameBegin(fd);

	Tempest::Device& dev = *impl_->device;
	Tempest::CommandBuffer cb = dev.commandBuffer();
	{
		auto enc = cb.startEncoding(dev);
		impl_->renderer->draw(impl_->target, enc, frameId, *wview, *cam, session->time(), session->tickCount());
		enc.setDebugMarker("openGothic-frame");
	}
	g3::gfx::frameEnd();
	return true;
}

} // namespace PortEngine
