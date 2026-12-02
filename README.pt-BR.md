# KeeTap

[English](README.md) · **Português**

Um dispositivo USB de uma tecla só que recebe toques em código morse e
assina logins SSH.

O KeeTap é o irmão maior do
[DigiMacro](https://github.com/marcocarnut/DigiMacro/blob/main/README.pt-BR.md).
Ele roda num ATmega32U4 (um DFRobot Beetle) em vez do ATtiny85 do Digispark.
Como o DigiMacro, atua como teclado e mouse programáveis, comandado por
código morse tocado num sensor de toque ou por um controle remoto
infravermelho, e pode digitar seus códigos TOTP de seis dígitos. O KeeTap
acrescenta:

- **Um assinador SSH.** Até duas chaves ECDSA P-256
  (`ecdsa-sha2-nistp256`), criadas na placa, que nunca saem dela. A placa só
  assina quando alguém toca um código cuja macro diz `{sign N}`. As chaves
  ficam cifradas com uma parte de 32 bytes guardada no computador, então a
  placa sozinha não serve de nada a um ladrão.
- **Um gerador de números aleatórios.** Um reservatório de entropia
  alimentado pelo ruído do próprio chip (a referência de bandgap, a
  variação do oscilador do watchdog), com testes de saúde, passando por uma
  esponja Ascon. O pedido `RANDOM` entrega a saída (`tools/ktrand.py`).
- **Um bipe** (`{tone}`), no mesmo disco piezoelétrico que serve de
  sensor de toque.
- **Um relógio que aprende o próprio desvio.** Cada vez que é acertado, ele
  se compara com a hora do computador e se ajusta.
- **Um bootloader próprio (o núcleo).** O aplicativo é atualizado via USB
  pela página de configuração, e as chaves SSH são apagadas a cada
  atualização.

A mesma página de configuração serve às duas placas:
**https://digimacro.postcogito.org** (Chrome ou Edge num computador).

**No Linux**, a placa só é acessível pelo root até que uma regra do udev
diga o contrário, tanto para a página quanto para o `keetap-agent`. O KeeTap
usa o mesmo ID USB do DigiMacro, então
[a regra do DigiMacro](https://github.com/marcocarnut/DigiMacro/blob/main/web/60-digimacro.rules)
vale para ele também:

    sudo cp 60-digimacro.rules /etc/udev/rules.d/
    sudo udevadm control --reload

Depois desconecte a placa e conecte de novo. No Windows e no macOS a página
não precisa de nada instalado.

O KeeTap se chamava TapKey até dezembro de 2026.

## Situação

O KeeTap funciona em placas reais e está em uso diário, mas ainda não foi
lançado. Veja o [PLAN.md](PLAN.md) para as etapas e as decisões por trás
delas, e o [FIDO2.md](FIDO2.md) para uma ideia em estudo (ambos em inglês).

## O que tem aqui

| | |
|---|---|
| [HARDWARE.md](HARDWARE.md) | as peças e a fiação (em inglês) |
| `core/` | o núcleo: o bootloader na seção de boot, o dispositivo USB, o protocolo de atualização |
| `app/` | o aplicativo: o firmware do DigiMacro trazido para o 32U4, mais o assinador, o gerador de números aleatórios e o relógio |
| `app/ecc/` | micro-ecc com o nosso trabalho para AVR: redução P-256 em assembly, redução de Barrett módulo n, multiplicação compacta, comb de base fixa (assinatura em 0,88 s) |
| `agent/` | `keetap-agent`, um agente SSH para placas KeeTap ([agent/README.md](agent/README.md), em inglês) |
| `tools/` | `kt.py` (informações, o relógio, atualizações), `ktsign.py` (o assinador à mão), `ktrand.py` (números aleatórios) |
| `test/` | testes no simulador para o núcleo e o aplicativo |

## Compilando

Você precisa de `avr-gcc`, `avr-libc`, GNU make e Python 3.

    make                 # core/keetap-core.hex, app/keetap.hex
    make flash           # por ISP (USBasp): o núcleo e o aplicativo, uma vez
    make test            # os testes no simulador e os do agente

Os testes no simulador usam o `sim32u4` do simavr-softusb, que esperam
encontrar em `../../simavr-softusb` (veja `test/Makefile`). Os testes do
agente só precisam do OpenSSH.

Com o núcleo na placa, atualize o aplicativo pela página de configuração ou
com `tools/kt.py update app/keetap.hex --wipe-keys`. Atualizações **apagam
as chaves SSH** de propósito: o firmware novo recebe a parte do
computador, então não pode encontrar chaves que conseguiria decifrar.

## IDs USB

Por enquanto o KeeTap usa `16c0:27db`, o mesmo ID do DigiMacro. O ID
próprio, do pid.codes, está pendente.

## Licença

Copyright © 2026 Marco Carnut.

O firmware, o agente e as ferramentas são software livre sob a **GNU
General Public License, versão 2**: veja [LICENSE](LICENSE). A descrição do
hardware ([HARDWARE.md](HARDWARE.md)) está sob a **CERN Open Hardware
Licence Version 2 – Permissive**. Você pode usar, montar, modificar e
compartilhar ambos à vontade.

Inclui trabalho de terceiros:

- [micro-ecc](https://github.com/kmackay/micro-ecc), de Kenneth MacKay,
  BSD 2-clause (`app/ecc/`, com os nossos acréscimos para AVR)
- [ascon-c](https://github.com/ascon/ascon-c), a permutação Ascon para
  AVR, CC0 (`app/ascon_permute.S`)

O KeeTap é construído sobre o DigiMacro (GPLv2) e o EPDPages, ambos do
mesmo autor.
