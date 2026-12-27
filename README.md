# Obs-Raw-Hotkeys

Atalhos globais do OBS Studio no Wayland (feito para KDE Plasma no CachyOS), usando os mesmos
atalhos de **Configurações → Atalhos**, inclusive várias ações na mesma tecla.

- `Projeto original`: https://github.com/codycwiseman/wayland-hotkeys-plus

## Como funciona
- `obs-raw-hotkeysd`: serviço isolado que lê teclado e mouse **somente enquanto o OBS está aberto**.
  O systemd o inicia quando o plugin se conecta, e ele encerra quando o OBS fecha.
- `obs-raw-hotkeys.so`: plugin que envia ao serviço os atalhos configurados e dispara as ações.
  Mudanças nos atalhos são aplicadas em cerca de 1 segundo.

## Instalação
Com o OBS fechado, nesta pasta:

    sudo pacman -S --needed base-devel cmake simde obs-studio qt6-base libinput libxkbcommon
    cmake -B build -DCMAKE_BUILD_TYPE=Release
    cmake --build build
    ./install.sh

Seu usuário não precisa estar no grupo `input` (para sair: `sudo gpasswd -d $USER input` e reinicie).
Desative outros plugins de atalhos globais e abra o OBS normalmente (sem `QT_QPA_PLATFORM=xcb`).

## Configuração: `/etc/obs-raw-hotkeys.conf`
| Linha | Efeito |
|---|---|
| `user 1000` | UID autorizado a usar o serviço |
| `layout br` / `variant abnt2` | layout do teclado |
| `numpad sim` | importa teclado numérico sem Ctrl/Alt/Super |
| `tudo sim` | importa qualquer atalho, inclusive letras sozinhas |
| `m`, `Shift+a` | libera uma combinação específica |

Sem `tudo sim`, letras, números e símbolos sozinhos ou só com Shift **não** são importados.
Depois de editar, feche e abra o OBS.
O `install.sh` não sobrescreve uma configuração existente.

## Segurança
- O serviço só aceita um processo chamado `obs` do usuário configurado. O nome pode ser falsificado:
  um programa malicioso do seu usuário ainda poderia ligar o serviço e pedir os tipos de combinação aceitos
  (por exemplo, saber quando Ctrl+C é pressionado).
- Com `tudo sim`, esse programa poderia capturar tudo o que você digita, inclusive senhas.
- Com `numpad sim`, números digitados no teclado numérico podem ser observados.

## Limitações
- A tecla não é bloqueada: o programa em foco também a recebe.
- Usa um único layout de teclado; a versão Flatpak do OBS não é suportada.
- Com o OBS em foco, quem trata a tecla é o próprio OBS.

## Problemas
    systemctl status obs-raw-hotkeys.socket
    systemctl is-active obs-raw-hotkeys.service   # active só com o OBS aberto
    journalctl -u obs-raw-hotkeys -b     # mostra atalhos aceitos e recusados
No log do OBS, procure `[raw-hotkeys]`.

## Remover
    sudo systemctl disable --now obs-raw-hotkeys.socket
    sudo systemctl stop obs-raw-hotkeys.service
    sudo rm /usr/local/bin/obs-raw-hotkeysd /etc/systemd/system/obs-raw-hotkeys.{service,socket} /etc/obs-raw-hotkeys.conf
    sudo systemctl daemon-reload
    rm -r ~/.config/obs-studio/plugins/obs-raw-hotkeys
