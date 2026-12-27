// Plugin: recebe do serviço as combinações liberadas e dispara os atalhos do OBS.
#include <obs-module.h>

#include <QGuiApplication>
#include <QSocketNotifier>
#include <QTimer>

#include <linux/input.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

#include <algorithm>
#include <array>
#include <cstring>
#include <map>
#include <set>
#include <vector>

#include "protocol.h"

OBS_DECLARE_MODULE()

static int sock = -1;
static QSocketNotifier *notifier;
static QTimer *timer;
static std::map<uint32_t, std::vector<obs_hotkey_id>> held;
static std::map<obs_hotkey_id, int> refs;
static std::map<obs_key_t, std::vector<uint32_t>> symsOf; // tecla do OBS -> keysyms
static std::vector<std::array<uint32_t, 3>> lastSent;

struct Match {
	obs_key_combination_t combo;
	std::vector<obs_hotkey_id> ids;
};

static bool collect(void *data, size_t, obs_hotkey_binding_t *binding)
{
	auto *m = static_cast<Match *>(data);
	obs_key_combination_t c = obs_hotkey_binding_get_key_combination(binding);
	if (c.key == m->combo.key && c.modifiers == m->combo.modifiers)
		m->ids.push_back(obs_hotkey_binding_get_hotkey_id(binding));
	return true;
}

// Inverte obs_key_from_virtual_key, a mesma função usada ao receber a tecla.
static void buildSymTable()
{
	auto add = [](uint32_t first, uint32_t last) {
		for (uint32_t s = first; s <= last; s++) {
			obs_key_t k = obs_key_from_virtual_key(s);
			if (k != OBS_KEY_NONE)
				symsOf[k].push_back(s);
		}
	};
	add(0x20, 0xffff);
	add(0x1008ff00, 0x1008ffff);
}

static bool gather(void *data, size_t, obs_hotkey_binding_t *binding)
{
	auto *out = static_cast<std::set<std::array<uint32_t, 3>> *>(data);
	obs_key_combination_t c = obs_hotkey_binding_get_key_combination(binding);
	uint32_t mods = 0;
	if (c.modifiers & INTERACT_SHIFT_KEY)
		mods |= ORH_SHIFT;
	if (c.modifiers & INTERACT_CONTROL_KEY)
		mods |= ORH_CTRL;
	if (c.modifiers & INTERACT_ALT_KEY)
		mods |= ORH_ALT;
	if (c.modifiers & INTERACT_COMMAND_KEY)
		mods |= ORH_SUPER;

	const uint32_t buttons[] = {BTN_LEFT, BTN_RIGHT, BTN_MIDDLE, BTN_SIDE, BTN_EXTRA};
	const obs_key_t mouse[] = {OBS_KEY_MOUSE1, OBS_KEY_MOUSE2, OBS_KEY_MOUSE3, OBS_KEY_MOUSE4, OBS_KEY_MOUSE5};
	for (int i = 0; i < 5; i++) {
		if (c.key == mouse[i]) {
			out->insert({mods, 0, buttons[i]});
			return true;
		}
	}
	if (c.key == OBS_KEY_NONE) {
		if (mods)
			out->insert({mods, 0, 0});
		return true;
	}
	for (uint32_t sym : symsOf[c.key])
		out->insert({mods, sym, 0});
	return true;
}

// Reenvia a lista sempre que os atalhos do OBS mudarem.
static void syncCombos()
{
	if (sock < 0)
		return;
	std::set<std::array<uint32_t, 3>> now;
	obs_enum_hotkey_bindings(gather, &now);
	std::vector<std::array<uint32_t, 3>> msg = {{0, 0, 0}};
	msg.insert(msg.end(), now.begin(), now.end());
	msg.resize(std::min<size_t>(msg.size(), ORH_MAX));
	if (msg == lastSent)
		return;
	static_assert(sizeof(msg[0]) == sizeof(OrhCombo), "formato do protocolo");
	ssize_t size = msg.size() * sizeof(msg[0]);
	if (send(sock, msg.data(), size, MSG_NOSIGNAL | MSG_DONTWAIT) == size)
		lastSent = msg;
}

static obs_key_t toObsKey(const OrhEvent &e)
{
	switch (e.code) {
	case BTN_LEFT: return OBS_KEY_MOUSE1;
	case BTN_RIGHT: return OBS_KEY_MOUSE2;
	case BTN_MIDDLE: return OBS_KEY_MOUSE3;
	case BTN_SIDE: return OBS_KEY_MOUSE4;
	case BTN_EXTRA: return OBS_KEY_MOUSE5;
	default: return e.sym ? obs_key_from_virtual_key(e.sym) : OBS_KEY_NONE;
	}
}

static void press(const OrhEvent &e)
{
	if (QGuiApplication::applicationState() == Qt::ApplicationActive)
		return;
	uint32_t mods = 0;
	if (e.mods & ORH_SHIFT)
		mods |= INTERACT_SHIFT_KEY;
	if (e.mods & ORH_CTRL)
		mods |= INTERACT_CONTROL_KEY;
	if (e.mods & ORH_ALT)
		mods |= INTERACT_ALT_KEY;
	if (e.mods & ORH_SUPER)
		mods |= INTERACT_COMMAND_KEY;

	Match m{{mods, toObsKey(e)}, {}};
	if (m.combo.key == OBS_KEY_NONE && (e.sym || !mods))
		return;
	obs_enum_hotkey_bindings(collect, &m);
	if (m.ids.empty())
		return;
	held[e.code] = m.ids;
	for (obs_hotkey_id id : m.ids)
		if (refs[id]++ == 0)
			obs_hotkey_trigger_routed_callback(id, true);
}

static void release(uint32_t code)
{
	auto it = held.find(code);
	if (it == held.end())
		return;
	for (obs_hotkey_id id : it->second)
		if (--refs[id] == 0)
			obs_hotkey_trigger_routed_callback(id, false);
	held.erase(it);
}

static void disconnectService()
{
	if (sock < 0)
		return;
	notifier->setEnabled(false);
	notifier->deleteLater();
	notifier = nullptr;
	close(sock);
	sock = -1;
}

static void readEvents()
{
	OrhEvent e;
	ssize_t n = recv(sock, &e, sizeof(e), MSG_DONTWAIT);
	if (n == sizeof(e)) {
		if (e.down)
			press(e);
		else
			release(e.code);
		return;
	}
	disconnectService();
	while (!held.empty()) // serviço caiu: não deixa push-to-talk preso
		release(held.begin()->first);
}

static void connectService()
{
	if (sock >= 0)
		return;
	int fd = socket(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC, 0);
	sockaddr_un addr = {};
	addr.sun_family = AF_UNIX;
	strcpy(addr.sun_path, ORH_SOCKET);
	if (connect(fd, (sockaddr *)&addr, sizeof(addr))) {
		close(fd);
		return;
	}
	sock = fd;
	lastSent.clear();
	notifier = new QSocketNotifier(sock, QSocketNotifier::Read);
	QObject::connect(notifier, &QSocketNotifier::activated, [] { readEvents(); });
	blog(LOG_INFO, "[raw-hotkeys] conectado ao serviço");
}

bool obs_module_load(void)
{
	if (!QGuiApplication::platformName().startsWith("wayland"))
		return true;
	buildSymTable();
	timer = new QTimer();
	QObject::connect(timer, &QTimer::timeout, [] {
		connectService();
		syncCombos();
	});
	timer->start(1000);
	return true;
}

void obs_module_unload(void)
{
	delete timer;
	disconnectService();
}
