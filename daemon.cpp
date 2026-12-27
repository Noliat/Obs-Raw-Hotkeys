// Serviço: lê teclado/mouse e repassa SOMENTE as combinações de /etc/obs-raw-hotkeys.conf.
#include "protocol.h"

#include <fcntl.h>
#include <libinput.h>
#include <libudev.h>
#include <linux/input.h>
#include <poll.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <unistd.h>
#include <xkbcommon/xkbcommon.h>

#include <algorithm>
#include <cerrno>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <set>
#include <sstream>
#include <string>
#include <vector>

using Combo = OrhCombo;
struct Client {
	int fd;
	std::vector<Combo> combos; // atalhos pedidos pelo plugin e aceitos
	std::set<uint32_t> sent;   // teclas cujo "down" foi enviado
};

static std::vector<Combo> allowed; // linhas fixas da configuração (só root edita)
static std::vector<Client> clients;
static bool allowNumpad, allowAll;
static uid_t allowedUid = (uid_t)-1;
static std::string layout = "br", variant;
static bool numLockLed;

static bool parseCombo(const std::string &text, Combo &c)
{
	c = {0, 0, 0};
	std::stringstream ss(text);
	std::string part;
	while (std::getline(ss, part, '+')) {
		std::string p = part;
		std::transform(p.begin(), p.end(), p.begin(), ::tolower);
		if (p == "ctrl")
			c.mods |= ORH_CTRL;
		else if (p == "shift")
			c.mods |= ORH_SHIFT;
		else if (p == "alt")
			c.mods |= ORH_ALT;
		else if (p == "super")
			c.mods |= ORH_SUPER;
		else if (c.sym || c.button)
			return false;
		else if (p == "mouse1")
			c.button = BTN_LEFT;
		else if (p == "mouse2")
			c.button = BTN_RIGHT;
		else if (p == "mouse3")
			c.button = BTN_MIDDLE;
		else if (p == "mouse4")
			c.button = BTN_SIDE;
		else if (p == "mouse5")
			c.button = BTN_EXTRA;
		else if (!(c.sym = xkb_keysym_from_name(part.c_str(), XKB_KEYSYM_CASE_INSENSITIVE)))
			return false;
	}
	return c.mods || c.sym || c.button;
}

static void loadConfig()
{
	std::ifstream in("/etc/obs-raw-hotkeys.conf");
	std::string line;
	while (std::getline(in, line)) {
		std::stringstream ss(line);
		std::string key, value;
		ss >> key >> value;
		if (key.empty() || key[0] == '#')
			continue;
		Combo c;
		if (key == "user")
			allowedUid = (uid_t)std::stoul(value);
		else if (key == "layout")
			layout = value;
		else if (key == "variant")
			variant = value;
		else if (key == "numpad")
			allowNumpad = value == "sim";
		else if (key == "tudo")
			allowAll = value == "sim";
		else if (parseCombo(key, c))
			allowed.push_back(c);
		else
			fprintf(stderr, "combinacao invalida: %s\n", key.c_str());
	}
}

static int openDevice(const char *path, int flags, void *)
{
	int fd = open(path, flags);
	if (fd < 0)
		return -errno;
	unsigned char leds[LED_MAX / 8 + 1] = {};
	if (ioctl(fd, EVIOCGLED(sizeof(leds)), leds) >= 0 && (leds[0] & (1 << LED_NUML)))
		numLockLed = true;
	return fd;
}
static void closeDevice(int fd, void *) { close(fd); }
static const libinput_interface iface = {openDevice, closeDevice};

// Pedidos automáticos que não revelam o que é digitado.
static bool safe(const Combo &c)
{
	if (allowAll || c.button || (c.mods & (ORH_CTRL | ORH_ALT | ORH_SUPER)))
		return true;
	uint32_t s = c.sym;
	if (!s)
		return c.mods != 0; // só modificador
	return (s >= XKB_KEY_F1 && s <= XKB_KEY_F35) || s >= 0x1008ff00 || // multimídia
	       (s >= XKB_KEY_Home && s <= XKB_KEY_Begin) || s == XKB_KEY_Insert || s == XKB_KEY_Pause ||
	       s == XKB_KEY_Print || s == XKB_KEY_Scroll_Lock || s == XKB_KEY_Menu ||
	       (allowNumpad && s >= XKB_KEY_KP_Space && s <= XKB_KEY_KP_9);
}

static void sendTo(Client &c, const OrhEvent &e)
{
	if (send(c.fd, &e, sizeof(e), MSG_NOSIGNAL | MSG_DONTWAIT) != sizeof(e))
		shutdown(c.fd, SHUT_RDWR); // o loop principal remove
}

template<class F> static void emit(uint32_t code, uint32_t mods, uint32_t sym, F match)
{
	for (Client &cl : clients) {
		if (std::any_of(allowed.begin(), allowed.end(), match) ||
		    std::any_of(cl.combos.begin(), cl.combos.end(), match)) {
			cl.sent.insert(code);
			sendTo(cl, {1, code, mods, sym});
		}
	}
}

// false = desconectar
static bool receive(Client &cl)
{
	Combo buf[ORH_MAX];
	ssize_t n = recv(cl.fd, buf, sizeof(buf), MSG_DONTWAIT);
	if (n < (ssize_t)sizeof(Combo) || n % sizeof(Combo))
		return false;
	cl.combos.clear();
	int refused = 0;
	for (size_t i = 1; i < n / sizeof(Combo); i++) {
		if (safe(buf[i]))
			cl.combos.push_back(buf[i]);
		else
			refused++;
	}
	fprintf(stderr, "atalhos recebidos: %zu aceitos, %d recusados\n", cl.combos.size(), refused);
	return true;
}

static uint32_t modifiers(xkb_state *state)
{
	auto on = [&](const char *n) {
		return xkb_state_mod_name_is_active(state, n, XKB_STATE_MODS_EFFECTIVE) > 0;
	};
	return (on(XKB_MOD_NAME_SHIFT) ? ORH_SHIFT : 0) | (on(XKB_MOD_NAME_CTRL) ? ORH_CTRL : 0) |
	       (on(XKB_MOD_NAME_ALT) ? ORH_ALT : 0) | (on(XKB_MOD_NAME_LOGO) ? ORH_SUPER : 0);
}

static void release(uint32_t code)
{
	for (Client &c : clients)
		if (c.sent.erase(code))
			sendTo(c, {0, code, 0, 0});
}

static void handle(libinput_event *ev, xkb_keymap *keymap, xkb_state *state)
{
	libinput_event_type type = libinput_event_get_type(ev);
	if (type == LIBINPUT_EVENT_KEYBOARD_KEY) {
		auto *k = libinput_event_get_keyboard_event(ev);
		uint32_t code = libinput_event_keyboard_get_key(k);
		bool down = libinput_event_keyboard_get_key_state(k) == LIBINPUT_KEY_STATE_PRESSED;
		uint32_t count = libinput_event_keyboard_get_seat_key_count(k);
		if (down ? count != 1 : count != 0)
			return;
		xkb_state_update_key(state, code + 8, down ? XKB_KEY_DOWN : XKB_KEY_UP);
		if (!down)
			return release(code);

		xkb_keysym_t sym = xkb_state_key_get_one_sym(state, code + 8);
		const xkb_keysym_t *syms;
		xkb_keysym_t base = xkb_keymap_key_get_syms_by_level(keymap, code + 8, 0, 0, &syms) > 0 ? syms[0] : sym;
		if (sym >= XKB_KEY_Shift_L && sym <= XKB_KEY_Hyper_R && sym != XKB_KEY_Caps_Lock &&
		    sym != XKB_KEY_Shift_Lock)
			sym = base = 0;
		uint32_t mods = modifiers(state);
		emit(code, mods, sym, [&](const Combo &c) {
			return !c.button && c.mods == mods && (c.sym ? (c.sym == base || c.sym == sym) : !base);
		});
	} else if (type == LIBINPUT_EVENT_POINTER_BUTTON) {
		auto *p = libinput_event_get_pointer_event(ev);
		uint32_t button = libinput_event_pointer_get_button(p);
		if (libinput_event_pointer_get_button_state(p) == LIBINPUT_BUTTON_STATE_RELEASED)
			return release(button);
		uint32_t mods = modifiers(state);
		emit(button, mods, 0, [&](const Combo &c) { return c.button == button && c.mods == mods; });
	}
}

constexpr int SERVER = 3; // socket entregue pelo systemd

// Só aceita o usuário configurado, vindo de um processo chamado "obs".
static void acceptClient()
{
	int fd = accept4(SERVER, nullptr, nullptr, SOCK_CLOEXEC);
	if (fd < 0)
		return;
	ucred cred = {};
	socklen_t len = sizeof(cred);
	std::string name;
	if (!getsockopt(fd, SOL_SOCKET, SO_PEERCRED, &cred, &len) && cred.uid == allowedUid) {
		std::ifstream comm("/proc/" + std::to_string(cred.pid) + "/comm");
		std::getline(comm, name);
	}
	if (name == "obs" && clients.size() < 4)
		clients.push_back({fd, {}, {}});
	else
		close(fd);
}

int main()
{
	loadConfig();
	if (allowedUid == (uid_t)-1) {
		fprintf(stderr, "falta a linha 'user <uid>' na configuracao\n");
		return 1;
	}

	// Nenhum dispositivo é aberto antes de o OBS se conectar.
	acceptClient();
	if (clients.empty())
		return 0;

	xkb_context *ctx = xkb_context_new(XKB_CONTEXT_NO_FLAGS);
	xkb_rule_names names = {};
	names.layout = layout.c_str();
	names.variant = variant.c_str();
	xkb_keymap *keymap = ctx ? xkb_keymap_new_from_names(ctx, &names, XKB_KEYMAP_COMPILE_NO_FLAGS) : nullptr;
	xkb_state *state = keymap ? xkb_state_new(keymap) : nullptr;
	udev *u = udev_new();
	libinput *li = u ? libinput_udev_create_context(&iface, nullptr, u) : nullptr;
	if (!state || !li || libinput_udev_assign_seat(li, "seat0") != 0) {
		fprintf(stderr, "falha ao iniciar libinput/xkbcommon\n");
		return 1;
	}

	bool first = true;
	for (;;) {
		libinput_dispatch(li);
		while (libinput_event *ev = libinput_get_event(li)) {
			handle(ev, keymap, state);
			libinput_event_destroy(ev);
		}
		if (first && numLockLed) {
			xkb_state_update_key(state, KEY_NUMLOCK + 8, XKB_KEY_DOWN);
			xkb_state_update_key(state, KEY_NUMLOCK + 8, XKB_KEY_UP);
		}
		first = false;

		std::vector<pollfd> fds = {{libinput_get_fd(li), POLLIN, 0}, {SERVER, POLLIN, 0}};
		for (const Client &c : clients)
			fds.push_back({c.fd, POLLIN, 0});
		if (poll(fds.data(), fds.size(), -1) < 0) {
			if (errno == EINTR)
				continue;
			return 1;
		}

		for (size_t i = fds.size(); i-- > 2;) {
			if (fds[i].revents && !receive(clients[i - 2])) {
				close(fds[i].fd);
				clients.erase(clients.begin() + (i - 2));
			}
		}
		if (fds[1].revents & POLLIN)
			acceptClient();
		if (clients.empty())
			return 0; // OBS fechou: encerra e libera o teclado
	}
}
