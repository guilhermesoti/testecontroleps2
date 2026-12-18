# Testador de controles e memory card do PS2 — Retrogames

Programa (ELF) para a bancada da assistência: mostra os **dois controles** na tela, com cada botão
acendendo, e testa os **memory cards** dos dois slots.

![Testador rodando no PS2 de verdade (foto da placa de captura)](captura_ps2_real.jpg)

**Download:** pegue o `testador_ps2.elf` na [página de releases](https://github.com/guilhermesoti/testecontroleps2/releases/latest).

## O que testa

**Controles (porta 1 e porta 2)**
- todos os 16 botões, com a cor do botão mudando para verde depois que ele foi apertado uma vez;
- **pressão** dos 12 botões analógicos do DualShock 2 (barras embaixo do desenho);
- **analógicos**: posição X/Y de 0 a 255 e as 4 marcas de cada stick, que acendem quando ele chega ao fim
  naquela direção (bom para achar stick que não chega ao fim de curso);
- tipo do controle (digital, DualShock, DualShock 2) e modo (digital, analógico, analógico + pressão);
- **vibração**: `SELECT+L1` liga o motor pequeno, `SELECT+R1` o grande (enquanto segura);
- contador "BOTÕES x/16 · ANALÓG. x/8"; com tudo testado aparece **TUDO TESTADO: OK!**;
- `SELECT+START` segurado 1,5 s zera a lista daquele controle (trocar o controle também zera).

**Memory cards (slot 1 e slot 2)**
- tipo (PS2 / PS1), se está formatado, KB livres e quantidade de saves;
- `SELECT+TRIÂNGULO`: teste de gravação e leitura — grava 32 KB na pasta `RGTESTE`, lê de volta,
  confere byte a byte, mostra a velocidade (KB/s) e apaga a pasta. Os saves do cliente não são tocados.
  Precisa de 40 KB livres.

## Como usar
Copie `testador_ps2.elf` para o pendrive ou memory card e abra pelo wLaunchELF/uLaunchELF, FMCB ou OPL.
Funciona em NTSC e PAL (imagem 640x448 entrelaçada; no PAL fica centrada).

## Compilar
```sh
make          # precisa de PS2SDK e GSKIT no ambiente (o ~/.bashrc já exporta)
make limpa
```
Os módulos do IOP (`sio2man`, `padman`, `mcman`, `mcserv` do PS2SDK) vão embutidos no ELF; o
programa reinicia o IOP no começo (menos quando vem do PS2LINK, `host:`).

## Testado
- **PS2 Slim da bancada** (17/12/2026), pela rede com o PS2LINK e os dois controles da ps2bot:
  botões, pressão, analógicos e vibração nas duas portas; memory card de 8 MB com 11 saves
  (teste OK, ~36 KB/s gravando e ~426 KB/s lendo, espaço livre igual antes e depois).
- **PCSX2 2.x** (Xvfb): desenho, cartão formatado pelo mymcplus (2 saves) e cartão sem formatação.
  Nesta máquina o roteiro do PCSX2 não entrega as teclas ao emulador (o `exemplo.elf` do kit também
  não recebe), por isso os botões foram testados no console.

## Arquivos
- `main.c` — tudo: IOP, controles, memory card, desenho (gsKit) e texto (fonte 8x8 do PS2SDK com acentos);
- `Makefile`;
- `testes/` — capturas e cartão de teste do PCSX2 (fora do git).
