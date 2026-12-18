/*
 * Testador de controles e memory card do PS2 — Retrogames (v1.0, 17/12/2026)
 *
 * - Dois controles desenhados na tela (porta 1 e porta 2), com cada botão acendendo,
 *   a força da pressão (DualShock 2), os analógicos se mexendo e a lista do que já foi testado.
 * - Vibração: SELECT+L1 (motor pequeno) e SELECT+R1 (motor grande).
 * - Memory card: tipo, espaço livre e saves de cada slot; SELECT+TRIÂNGULO faz um teste de
 *   gravação e leitura (32 KB numa pasta própria, conferidos e apagados no fim).
 * - SELECT+START segurado 1,5 s zera a lista de botões testados daquele controle.
 *
 * Módulos do IOP: sio2man/padman/mcman/mcserv do PS2SDK embutidos no ELF (protocolo do XPADMAN:
 * libpadx + mcInit(MC_TYPE_XMC)). O IOP é reiniciado no começo, a não ser vindo do PS2LINK (host:).
 * Vídeo: gsKit, 640x448 (NTSC) ou 640x512 (PAL, o desenho fica centrado), entrelaçado em FRAME.
 * Texto: a fonte 8x8 do PS2SDK (msx, da libdebug) numa textura, com acentos montados por cima.
 */
#include <stdio.h>
#include <string.h>
#include <math.h>
#include <malloc.h>
#include <kernel.h>
#include <sifrpc.h>
#include <loadfile.h>
#include <iopcontrol.h>
#include <sbv_patches.h>
#include <libpad.h>
#include <libmc.h>
#include <gsKit.h>
#include <dmaKit.h>

#define VERSAO "v1.0"

extern unsigned char sio2man_irx[], padman_irx[], mcman_irx[], mcserv_irx[];
extern unsigned int size_sio2man_irx, size_padman_irx, size_mcman_irx, size_mcserv_irx;
extern unsigned char msx[];   /* fonte 8x8 da libdebug */

static GSGLOBAL *gs;
static float OY;              /* deslocamento vertical (PAL: o desenho de 448 linhas fica no meio) */
static int quadro;

/* ------------------------------------------------------------------ cores */
static u64 cor(u32 rgb, int a)
{
    return GS_SETREG_RGBAQ((rgb >> 16) & 255, (rgb >> 8) & 255, rgb & 255, a, 0);
}
#define C(rgb) cor((rgb), 0x80)

/* t = 0..1 de a para b */
static u32 mistura(u32 a, u32 b, float t)
{
    u32 r = 0;
    int s;
    if (t < 0) t = 0;
    if (t > 1) t = 1;
    for (s = 0; s < 24; s += 8) {
        int ca = (a >> s) & 255, cb = (b >> s) & 255;
        r |= (u32)(ca + (int)((cb - ca) * t)) << s;
    }
    return r;
}

/* paleta */
enum {
    COR_FUNDO1 = 0x0E1433, COR_FUNDO2 = 0x04050C, COR_PAINEL = 0x0D1129, COR_BORDA = 0x262F5E,
    COR_DOURADO = 0xF2C14E, COR_TEXTO = 0xC8D0F0, COR_CINZA = 0x8088A8, COR_APAGADO = 0x4A5274,
    COR_VERDE = 0x46E08A, COR_VERMELHO = 0xFF5A5A, COR_LARANJA = 0xFF9F3A, COR_AZUL = 0x39C6FF,
    COR_CORPO = 0x1B1F31, COR_CORPO_LUZ = 0x2A3050, COR_POCO = 0x10131F, COR_TECLA = 0x2A2F45,
    COR_TESTADO = 0x1F4A39,
    COR_TRI = 0x40D9A0, COR_CIRC = 0xFF5A6E, COR_XIS = 0x6FA8FF, COR_QUAD = 0xF08CD8
};

/* ------------------------------------------------------------------ primitivas */
static float SN[33], CS[33];   /* 32 passos de 11,25 graus */

static void tabelas(void)
{
    int i;
    for (i = 0; i <= 32; i++) {
        CS[i] = cosf(i * 6.2831853f / 32.0f);
        SN[i] = sinf(i * 6.2831853f / 32.0f);
    }
}

static void ret(float x, float y, float w, float h, u64 c)
{
    gsKit_prim_sprite(gs, x, y + OY, x + w, y + h + OY, 1, c);
}

static void tri(float x1, float y1, float x2, float y2, float x3, float y3, u64 c)
{
    gsKit_prim_triangle(gs, x1, y1 + OY, x2, y2 + OY, x3, y3 + OY, 1, c);
}

static void quad(float x1, float y1, float x2, float y2, float x3, float y3, float x4, float y4, u64 c)
{
    /* faixa de triângulos: 1-2-3 e 2-3-4 */
    gsKit_prim_quad(gs, x1, y1 + OY, x2, y2 + OY, x3, y3 + OY, x4, y4 + OY, 1, c);
}

static void degrade_v(float x, float y, float w, float h, u64 cima, u64 baixo)
{
    gsKit_prim_quad_gouraud(gs, x, y + OY, x + w, y + OY, x, y + h + OY, x + w, y + h + OY, 1,
                            cima, cima, baixo, baixo);
}

static void degrade_h(float x, float y, float w, float h, u64 esq, u64 dir)
{
    gsKit_prim_quad_gouraud(gs, x, y + OY, x + w, y + OY, x, y + h + OY, x + w, y + h + OY, 1,
                            esq, dir, esq, dir);
}

static void circulo(float x, float y, float r, u64 c)
{
    int i;
    for (i = 0; i < 32; i++)
        tri(x, y, x + CS[i] * r, y + SN[i] * r, x + CS[i + 1] * r, y + SN[i + 1] * r, c);
}

static void anel(float x, float y, float r, float esp, u64 c)
{
    int i;
    float ri = r - esp;
    for (i = 0; i < 32; i++)
        quad(x + CS[i] * r, y + SN[i] * r, x + CS[i] * ri, y + SN[i] * ri,
             x + CS[i + 1] * r, y + SN[i + 1] * r, x + CS[i + 1] * ri, y + SN[i + 1] * ri, c);
}

/* quarto de círculo q: 0 = baixo-direita, 1 = baixo-esquerda, 2 = cima-esquerda, 3 = cima-direita */
static void quarto(float x, float y, float r, int q, u64 c)
{
    int i, k;
    for (i = 0; i < 8; i++) {
        k = q * 8 + i;
        tri(x, y, x + CS[k] * r, y + SN[k] * r, x + CS[k + 1] * r, y + SN[k + 1] * r, c);
    }
}

static void caixa(float x, float y, float w, float h, float r, u64 c)
{
    if (r * 2 > h) r = h / 2;
    if (r * 2 > w) r = w / 2;
    if (r < 1) { ret(x, y, w, h, c); return; }
    ret(x + r, y, w - 2 * r, h, c);
    ret(x, y + r, r, h - 2 * r, c);
    ret(x + w - r, y + r, r, h - 2 * r, c);
    quarto(x + w - r, y + h - r, r, 0, c);
    quarto(x + r, y + h - r, r, 1, c);
    quarto(x + r, y + r, r, 2, c);
    quarto(x + w - r, y + r, r, 3, c);
}

static void linha(float x1, float y1, float x2, float y2, float esp, u64 c)
{
    float dx = x2 - x1, dy = y2 - y1, l = sqrtf(dx * dx + dy * dy), nx, ny;
    if (l < 0.01f) return;
    nx = -dy / l * esp * 0.5f;
    ny = dx / l * esp * 0.5f;
    quad(x1 + nx, y1 + ny, x1 - nx, y1 - ny, x2 + nx, y2 + ny, x2 - nx, y2 - ny, c);
}

/* ------------------------------------------------------------------ texto */
static GSTEXTURE fonte;

/* glifos próprios nos códigos 1..5: til, agudo, grave, circunflexo (só as 2 linhas de cima) e o ponto do meio */
static const u8 extra[6][8] = {
    { 0 },
    { 0x68, 0xB0 },                 /* ~ */
    { 0x10, 0x20 },                 /* ´ */
    { 0x40, 0x20 },                 /* ` */
    { 0x20, 0x50 },                 /* ^ */
    { 0, 0, 0, 0x30, 0x30, 0, 0, 0 } /* · */
};

static void cria_fonte(void)
{
    u32 *px = memalign(128, 128 * 128 * 4);
    int c, r, b;
    if (!px) { printf("testador: sem memoria para a fonte\n"); SleepThread(); }
    memset(px, 0, 128 * 128 * 4);
    for (c = 0; c < 256; c++) {
        int gx = (c & 15) * 8, gy = (c >> 4) * 8;
        for (r = 0; r < 8; r++) {
            u8 bits = (c >= 1 && c <= 5) ? extra[c][r] : msx[c * 8 + r];
            for (b = 0; b < 8; b++)
                if (bits & (0x80 >> b)) px[(gy + r) * 128 + gx + b] = 0x80FFFFFFu;   /* ABGR: branco, alfa cheio */
        }
    }
    memset(&fonte, 0, sizeof(fonte));
    fonte.Width = 128;
    fonte.Height = 128;
    fonte.PSM = GS_PSM_CT32;
    fonte.TBW = 128 / 64;
    fonte.Mem = px;
    fonte.Filter = GS_FILTER_NEAREST;
    fonte.Vram = gsKit_vram_alloc(gs, gsKit_texture_size(128, 128, GS_PSM_CT32), GSKIT_ALLOC_USERBUFFER);
    gsKit_texture_upload(gs, &fonte);
}

/* cor de tinta para a textura (o GS modula: 0x80 = 1,0) */
static u64 tinta(u32 rgb, int a)
{
    return GS_SETREG_RGBAQ((((rgb >> 16) & 255) + 1) >> 1, (((rgb >> 8) & 255) + 1) >> 1, ((rgb & 255) + 1) >> 1, a, 0);
}

static void glifo(int c, float x, float y, float sx, float sy, u64 t)
{
    float u = (c & 15) * 8, v = (c >> 4) * 8;
    gsKit_prim_sprite_texture(gs, &fonte, x, y + OY, u, v, x + 8 * sx, y + 8 * sy + OY, u + 8, v + 8, 2, t);
}

/* Latin-1 -> letra base, acento (código 1..4) e se é maiúscula (o acento sobe) */
static void decompoe(int l1, int *base, int *ac, int *alto)
{
    *ac = 0;
    *alto = 0;
    *base = '?';
    switch (l1) {
    case 0xE1: *base = 'a'; *ac = 2; break;
    case 0xE0: *base = 'a'; *ac = 3; break;
    case 0xE2: *base = 'a'; *ac = 4; break;
    case 0xE3: *base = 'a'; *ac = 1; break;
    case 0xE9: *base = 'e'; *ac = 2; break;
    case 0xEA: *base = 'e'; *ac = 4; break;
    case 0xED: *base = 0xA1; break;            /* í já existe na fonte */
    case 0xF3: *base = 'o'; *ac = 2; break;
    case 0xF4: *base = 'o'; *ac = 4; break;
    case 0xF5: *base = 'o'; *ac = 1; break;
    case 0xFA: *base = 'u'; *ac = 2; break;
    case 0xFC: *base = 0x81; break;            /* ü */
    case 0xE7: *base = 0x87; break;            /* ç */
    case 0xC7: *base = 0x80; break;            /* Ç */
    case 0xB7: *base = 5; break;               /* · */
    case 0xC1: *base = 'A'; *ac = 2; *alto = 1; break;
    case 0xC0: *base = 'A'; *ac = 3; *alto = 1; break;
    case 0xC2: *base = 'A'; *ac = 4; *alto = 1; break;
    case 0xC3: *base = 'A'; *ac = 1; *alto = 1; break;
    case 0xC9: *base = 'E'; *ac = 2; *alto = 1; break;
    case 0xCA: *base = 'E'; *ac = 4; *alto = 1; break;
    case 0xCD: *base = 'I'; *ac = 2; *alto = 1; break;
    case 0xD3: *base = 'O'; *ac = 2; *alto = 1; break;
    case 0xD4: *base = 'O'; *ac = 4; *alto = 1; break;
    case 0xD5: *base = 'O'; *ac = 1; *alto = 1; break;
    case 0xDA: *base = 'U'; *ac = 2; *alto = 1; break;
    }
}

static int letras(const char *s)
{
    int n = 0;
    for (; *s; s++)
        if (((u8)*s & 0xC0) != 0x80) n++;
    return n;
}

static float largura(const char *s, float sx) { return letras(s) * 6 * sx; }

static void texto(float x, float y, float sx, float sy, u32 rgb, const char *s)
{
    const u8 *p = (const u8 *)s;
    u64 t = tinta(rgb, 0x80), sombra = GS_SETREG_RGBAQ(0, 0, 0, 0x50, 0);
    int passo;
    for (passo = 0; passo < 2; passo++) {     /* 0 = sombra, 1 = letra */
        float cx = x + (passo ? 0 : sx), cy = y + (passo ? 0 : sy);
        u64 tt = passo ? t : sombra;
        p = (const u8 *)s;
        while (*p) {
            int c = *p++, base = c, ac = 0, alto = 0;
            if (c >= 0xC2 && c <= 0xDF && (*p & 0xC0) == 0x80) {   /* UTF-8 de 2 bytes */
                int l1 = ((c & 0x1F) << 6) | (*p++ & 0x3F);
                decompoe(l1, &base, &ac, &alto);
            } else if (c >= 0x80) {
                while ((*p & 0xC0) == 0x80) p++;
                base = '?';
            }
            if (base != ' ') glifo(base, cx, cy, sx, sy, tt);
            if (ac) glifo(ac, cx, cy - (alto ? 2 * sy : 0), sx, sy, tt);
            cx += 6 * sx;
        }
    }
}

static void texto_centro(float cx, float y, float sx, float sy, u32 rgb, const char *s)
{
    texto(cx - largura(s, sx) / 2, y, sx, sy, rgb, s);
}

/* 6502 -> "6.502" */
static void milhar(char *out, int v)
{
    if (v >= 1000) sprintf(out, "%d.%03d", v / 1000, v % 1000);
    else sprintf(out, "%d", v);
}

/* ------------------------------------------------------------------ símbolos dos botões */
static void sim_triangulo(float x, float y, float s, float e, u64 c)
{
    float ax = x, ay = y - s, bx = x - s * 0.87f, by = y + s * 0.5f, cx = x + s * 0.87f, cy = y + s * 0.5f;
    linha(ax, ay, bx, by, e, c);
    linha(bx, by, cx, cy, e, c);
    linha(cx, cy, ax, ay, e, c);
}
static void sim_circulo(float x, float y, float s, float e, u64 c) { anel(x, y, s, e, c); }
static void sim_xis(float x, float y, float s, float e, u64 c)
{
    linha(x - s, y - s, x + s, y + s, e, c);
    linha(x - s, y + s, x + s, y - s, e, c);
}
static void sim_quadrado(float x, float y, float s, float e, u64 c)
{
    ret(x - s, y - s, 2 * s, e, c);
    ret(x - s, y + s - e, 2 * s, e, c);
    ret(x - s, y - s, e, 2 * s, c);
    ret(x + s - e, y - s, e, 2 * s, c);
}
/* seta: d = 0 cima, 1 baixo, 2 esquerda, 3 direita */
static void seta(float x, float y, float s, int d, u64 c)
{
    switch (d) {
    case 0: tri(x, y - s, x - s, y + s * 0.6f, x + s, y + s * 0.6f, c); break;
    case 1: tri(x, y + s, x - s, y - s * 0.6f, x + s, y - s * 0.6f, c); break;
    case 2: tri(x - s, y, x + s * 0.6f, y - s, x + s * 0.6f, y + s, c); break;
    default: tri(x + s, y, x - s * 0.6f, y - s, x - s * 0.6f, y + s, c); break;
    }
}

/* ------------------------------------------------------------------ controles */
/* ordem das pressões no padButtonStatus */
enum { P_DIR, P_ESQ, P_CIMA, P_BAIXO, P_TRI, P_CIRC, P_XIS, P_QUAD, P_L1, P_R1, P_L2, P_R2 };

typedef struct {
    int aberta, estado, cfg, conectado;
    int tem_pressao, tem_dualshock, tem_motor;
    u8 modo, modo_ant;
    u16 bt, bt_ant;              /* ATIVOS EM 1 (PAD_*) */
    u8 lx, ly, rx, ry;
    u8 p[12];
    u16 testados;                /* botões já apertados desde que conectou (ou desde o último zerar) */
    u8 extremos;                 /* 8 bits: esq-cima/baixo/esq/dir, dir-cima/baixo/esq/dir */
    int segura_reset, ignora;
    char act[6];
    int pressao_reentradas;
} Porta;

static Porta P[2];
static char padbuf[2][256] __attribute__((aligned(64)));
static int pedir_teste;

static void zera_teste(Porta *p)
{
    p->testados = 0;
    p->extremos = 0;
}

/* configura modo analógico, pressão e motores, um pedido por quadro (todos assíncronos) */
static void configura(int i)
{
    Porta *p = &P[i];
    int n, k;
    if (padGetReqState(i, 0) == PAD_RSTAT_BUSY) return;
    switch (p->cfg) {
    case 0:
        n = padInfoMode(i, 0, PAD_MODETABLE, -1);
        p->tem_dualshock = 0;
        for (k = 0; k < n; k++)
            if (padInfoMode(i, 0, PAD_MODETABLE, k) == PAD_TYPE_DUALSHOCK) p->tem_dualshock = 1;
        if (p->tem_dualshock && padInfoMode(i, 0, PAD_MODECURID, 0) != PAD_TYPE_DUALSHOCK)
            padSetMainMode(i, 0, PAD_MMODE_DUALSHOCK, PAD_MMODE_UNLOCK);
        p->cfg = 1;
        break;
    case 1:
        p->tem_pressao = padInfoPressMode(i, 0) == 1;
        if (p->tem_pressao) padEnterPressMode(i, 0);
        p->cfg = 2;
        break;
    case 2:
        p->tem_motor = padInfoAct(i, 0, -1, 0) > 0;
        if (p->tem_motor) {
            char alinha[6] = { 0, 1, (char)0xff, (char)0xff, (char)0xff, (char)0xff };
            padSetActAlign(i, 0, alinha);
        }
        p->cfg = 3;
        break;
    default:
        /* o ANALOG foi apertado e voltou ao analógico: a pressão precisa ser pedida de novo */
        if (p->tem_pressao && p->modo == 0x73 && p->pressao_reentradas < 20 && (quadro & 15) == 0) {
            padEnterPressMode(i, 0);
            p->pressao_reentradas++;
        }
        break;
    }
}

static void le_porta(int i)
{
    Porta *p = &P[i];
    struct padButtonStatus st;
    int e;

    if (!p->aberta) return;
    e = padGetState(i, 0);
    p->estado = e;
    if (e == PAD_STATE_DISCONN || e == PAD_STATE_ERROR) {
        if (p->conectado) zera_teste(p);
        p->conectado = 0;
        p->cfg = 0;
        p->bt = 0;
        p->modo = 0;
        p->tem_pressao = p->tem_dualshock = p->tem_motor = 0;
        p->act[0] = p->act[1] = 0;
        p->pressao_reentradas = 0;
        p->segura_reset = p->ignora = 0;
        return;
    }
    if (e == PAD_STATE_STABLE) configura(i);
    if (e != PAD_STATE_STABLE && e != PAD_STATE_FINDCTP1) return;
    if (padRead(i, 0, &st) == 0 || st.ok != 0) return;

    p->conectado = 1;
    p->modo_ant = p->modo;
    p->modo = st.mode;
    if (p->modo != p->modo_ant && p->modo == 0x79) p->pressao_reentradas = 0;
    p->bt_ant = p->bt;
    p->bt = 0xFFFF ^ st.btns;
    if ((st.mode >> 4) == 7) {
        p->lx = st.ljoy_h; p->ly = st.ljoy_v;
        p->rx = st.rjoy_h; p->ry = st.rjoy_v;
    } else {
        p->lx = p->ly = p->rx = p->ry = 128;
    }
    if (st.mode == 0x79) {
        p->p[P_DIR] = st.right_p;    p->p[P_ESQ] = st.left_p;
        p->p[P_CIMA] = st.up_p;      p->p[P_BAIXO] = st.down_p;
        p->p[P_TRI] = st.triangle_p; p->p[P_CIRC] = st.circle_p;
        p->p[P_XIS] = st.cross_p;    p->p[P_QUAD] = st.square_p;
        p->p[P_L1] = st.l1_p;        p->p[P_R1] = st.r1_p;
        p->p[P_L2] = st.l2_p;        p->p[P_R2] = st.r2_p;
    } else {
        memset(p->p, 0, sizeof(p->p));
    }

    /* SELECT+START segurado: zera a lista; depois ignora até soltar tudo */
    if ((p->bt & (PAD_SELECT | PAD_START)) == (PAD_SELECT | PAD_START)) {
        if (++p->segura_reset == 90) { zera_teste(p); p->ignora = 1; }
    } else {
        p->segura_reset = 0;
    }
    /* revisão 2: basta soltar SELECT e START (um botão preso num controle com defeito não trava a lista) */
    if (p->ignora && !(p->bt & (PAD_SELECT | PAD_START))) p->ignora = 0;
    if (!p->ignora) {
        p->testados |= p->bt;
        if ((p->modo >> 4) == 7) {
            if (p->ly < 40) p->extremos |= 1;
            if (p->ly > 215) p->extremos |= 2;
            if (p->lx < 40) p->extremos |= 4;
            if (p->lx > 215) p->extremos |= 8;
            if (p->ry < 40) p->extremos |= 16;
            if (p->ry > 215) p->extremos |= 32;
            if (p->rx < 40) p->extremos |= 64;
            if (p->rx > 215) p->extremos |= 128;
        }
    }

    /* SELECT+TRIÂNGULO (ao apertar): teste dos memory cards */
    if ((p->bt & PAD_SELECT) && (p->bt & PAD_TRIANGLE) && !(p->bt_ant & PAD_TRIANGLE)) pedir_teste = 1;

    /* vibração: SELECT+L1 motor pequeno, SELECT+R1 motor grande */
    if (p->tem_motor && p->cfg >= 3) {
        char m0 = ((p->bt & PAD_SELECT) && (p->bt & PAD_L1)) ? 1 : 0;
        char m1 = ((p->bt & PAD_SELECT) && (p->bt & PAD_R1)) ? (char)0xff : 0;
        if ((m0 != p->act[0] || m1 != p->act[1]) && padGetReqState(i, 0) != PAD_RSTAT_BUSY) {
            p->act[0] = m0;
            p->act[1] = m1;
            p->act[2] = p->act[3] = p->act[4] = p->act[5] = 0;
            padSetActDirect(i, 0, p->act);
        }
    }
}

static int conta_bits(u32 v)
{
    int n = 0;
    while (v) { n += v & 1; v >>= 1; }
    return n;
}

/* ------------------------------------------------------------------ memory card */
typedef struct {
    int lido, presente, tipo, livre, formatado, saves;
    int teste;                  /* 0 nenhum, 1 ok, -1 falhou, 2 não deu para testar */
    int kbs_grava, kbs_le;
    char msg[64];
} Cartao;

static Cartao M[2];
static int mc_tipo, mc_livre, mc_fmt;   /* o mcGetInfo escreve aqui */
static sceMcTblGetDir tabela[64] __attribute__((aligned(64)));
static u8 buf_grava[32768] __attribute__((aligned(64)));
static u8 buf_le[32768] __attribute__((aligned(64)));
enum { O_LER = 0x0001, O_ESCREVER_CRIAR = 0x0002 | 0x0200 };

/* espera o pedido do cartão; -999 se não havia pedido (a chamada mc* foi recusada) */
static int mc_espera(void)
{
    int cmd = 0, r = -999;
    if (mcSync(0, &cmd, &r) < 0) return -999;
    return r;
}

static void atualiza_cartao(int i)
{
    Cartao *m = &M[i];
    int r, k, n;
    if (mcGetInfo(i, 0, &mc_tipo, &mc_livre, &mc_fmt) != 0) return;
    r = mc_espera();
    /* 0 = o mesmo cartão, -1 = trocado (formatado), -2 = trocado (não formatado), menor = sem cartão */
    if (r < -2 || mc_tipo == 0) {
        if (m->presente || !m->lido) memset(m, 0, sizeof(*m));
        m->lido = 1;
        return;
    }
    if (r != 0 || !m->lido || !m->presente) {
        m->teste = 0;
        m->saves = -1;
        m->tipo = mc_tipo;
        m->formatado = mc_fmt;
        if (mc_tipo == MC_TYPE_PS2 && mc_fmt) {
            if (mcGetDir(i, 0, "/*", 0, 64, tabela) == 0) {
                n = mc_espera();
                if (n >= 0) m->saves = 0;
                for (k = 0; k < n && k < 64; k++)
                    if ((tabela[k].AttrFile & MC_ATTR_SUBDIR) && tabela[k].EntryName[0] != '.') m->saves++;
            }
        }
    }
    m->presente = 1;
    m->lido = 1;
    m->tipo = mc_tipo;
    m->livre = mc_livre;
    m->formatado = mc_fmt;
}

static u32 ciclos(void)
{
    u32 c;
    __asm__ volatile("mfc0 %0, $9" : "=r"(c));
    return c;
}
#define CICLOS_MS 294912u

static void teste_cartao(int i)
{
    Cartao *m = &M[i];
    const char *pasta = "/RGTESTE", *arq = "/RGTESTE/TESTE.BIN";
    int fd, r, off, k;
    u32 t0, t1, t2, t3, ms;

    m->kbs_grava = m->kbs_le = 0;
    if (!m->presente) { m->teste = 0; return; }     /* a linha de cima já diz que não tem cartão */
    if (m->tipo != MC_TYPE_PS2) { m->teste = 2; strcpy(m->msg, "só testa cartão de PS2"); return; }
    if (!m->formatado) { m->teste = -1; strcpy(m->msg, "cartão não formatado"); return; }
    if (m->livre < 40) { m->teste = 2; strcpy(m->msg, "precisa de 40 KB livres"); return; }

    for (k = 0; k < (int)sizeof(buf_grava); k++)
        buf_grava[k] = (u8)((k * 7 + i * 13 + quadro) ^ (k >> 8));
    memset(buf_le, 0, sizeof(buf_le));

    /* revisão: a pasta tem de ser criada AGORA; se já existe (-4), pode ser de outra pessoa: não mexe */
    r = mcMkDir(i, 0, pasta) == 0 ? mc_espera() : -999;
    if (r == -4) { m->teste = 2; strcpy(m->msg, "já existe a pasta RGTESTE"); return; }
    if (r < 0) { m->teste = -1; sprintf(m->msg, "não criou a pasta (erro %d)", r); return; }

    fd = mcOpen(i, 0, arq, O_ESCREVER_CRIAR) == 0 ? mc_espera() : -999;
    if (fd < 0) { m->teste = -1; sprintf(m->msg, "não abriu para gravar (%d)", fd); goto limpa; }
    t0 = ciclos();
    for (off = 0; off < (int)sizeof(buf_grava); off += 8192) {
        r = mcWrite(fd, buf_grava + off, 8192) == 0 ? mc_espera() : -999;
        if (r != 8192) {
            mcClose(fd); mc_espera();
            m->teste = -1; sprintf(m->msg, "falha ao gravar (%d)", r);
            goto limpa;
        }
    }
    mcClose(fd);
    mc_espera();
    t1 = ciclos();

    fd = mcOpen(i, 0, arq, O_LER) == 0 ? mc_espera() : -999;
    if (fd < 0) { m->teste = -1; sprintf(m->msg, "não abriu para ler (%d)", fd); goto limpa; }
    t2 = ciclos();
    for (off = 0; off < (int)sizeof(buf_le); off += 8192) {
        r = mcRead(fd, buf_le + off, 8192) == 0 ? mc_espera() : -999;
        if (r != 8192) {
            mcClose(fd); mc_espera();
            m->teste = -1; sprintf(m->msg, "falha ao ler (%d)", r);
            goto limpa;
        }
    }
    mcClose(fd);
    mc_espera();
    t3 = ciclos();

    if (memcmp(buf_grava, buf_le, sizeof(buf_grava)) != 0) {
        for (k = 0; k < (int)sizeof(buf_grava) && buf_grava[k] == buf_le[k]; k++) {}
        m->teste = -1;
        sprintf(m->msg, "dados diferentes no byte %d", k);
        goto limpa;
    }
    ms = (t1 - t0) / CICLOS_MS;
    m->kbs_grava = ms ? (int)(32000u / ms) : 0;
    ms = (t3 - t2) / CICLOS_MS;
    m->kbs_le = ms ? (int)(32000u / ms) : 0;
    m->teste = 1;
    strcpy(m->msg, "OK");

limpa:   /* só chega aqui depois de criar a pasta: ela e o arquivo são do teste */
    if (mcDelete(i, 0, arq) == 0) mc_espera();
    r = mcDelete(i, 0, pasta) == 0 ? mc_espera() : -999;
    if (r < 0 && m->teste == 1) { m->teste = -1; sprintf(m->msg, "não apagou a pasta RGTESTE (%d)", r); }
}

/* ------------------------------------------------------------------ desenho do controle */
static float forca(const Porta *p, u16 mask, int pi)
{
    float f;
    if (!(p->bt & mask)) return 0;
    if (p->modo == 0x79 && pi >= 0) {
        f = p->p[pi] / 255.0f;
        return f < 0.25f ? 0.25f : f;
    }
    return 1;
}

static u32 cor_tecla(const Porta *p, u16 mask)
{
    return (p->testados & mask) ? COR_TESTADO : COR_TECLA;
}

static void tecla_ombro(float x, float y, float w, float h, const Porta *p, u16 mask, int pi, u32 destaque, u32 contorno)
{
    float f = forca(p, mask, pi);
    caixa(x - 2, y - 2, w + 4, h + 4, 8, C(contorno));
    caixa(x, y, w, h, 6, C(mistura(cor_tecla(p, mask), destaque, f)));
    if (f > 0) caixa(x + 3, y + 2, w - 6, 4, 2, cor(0xFFFFFF, 0x30));
}

static void botao_face(float x, float y, const Porta *p, u16 mask, int pi, u32 col, int tipo)
{
    float f = forca(p, mask, pi);
    u32 base = cor_tecla(p, mask);
    u64 simb;
    if (f > 0) {
        circulo(x, y, 17, cor(col, (int)(0x28 * f)));
        circulo(x, y, 14, cor(col, (int)(0x30 * f)));
    }
    circulo(x, y + 1.5f, 11.5f, C(0x07080E));                      /* sombra */
    circulo(x, y, 11, C(mistura(base, mistura(col, 0x000000, 0.35f), f)));
    anel(x, y, 11, 1.5f, cor(0xFFFFFF, 0x18));
    simb = C(f > 0 ? mistura(col, 0xFFFFFF, f * 0.7f) : col);
    switch (tipo) {
    case 0: sim_triangulo(x, y + 1, 6, 2, simb); break;
    case 1: sim_circulo(x, y, 6, 2, simb); break;
    case 2: sim_xis(x, y, 4.5f, 2, simb); break;
    default: sim_quadrado(x, y, 5, 2, simb); break;
    }
}

static void tecla_dpad(float x, float y, float w, float h, const Porta *p, u16 mask, int pi, int dir, u32 destaque)
{
    float f = forca(p, mask, pi);
    ret(x, y, w, h, C(mistura(cor_tecla(p, mask), destaque, f)));
    seta(x + w / 2, y + h / 2, 3.5f, dir, C(f > 0 ? 0xFFFFFF : 0x7A82A6));
}

static void silhueta(float cx, float cy, float g, u64 c)
{
    caixa(cx - 116 - g, cy - 52 - g, 232 + 2 * g, 74 + 2 * g, 26 + g, c);
    /* cabos (grips) */
    circulo(cx - 88, cy + 18, 34 + g, c);
    circulo(cx - 98, cy + 50, 26 + g, c);
    quad(cx - 122 - g, cy + 18, cx - 54 + g, cy + 18, cx - 124 - g, cy + 50, cx - 72 + g, cy + 50, c);
    circulo(cx + 88, cy + 18, 34 + g, c);
    circulo(cx + 98, cy + 50, 26 + g, c);
    quad(cx + 54 - g, cy + 18, cx + 122 + g, cy + 18, cx + 72 - g, cy + 50, cx + 124 + g, cy + 50, c);
    /* parte de baixo, entre os cabos (analógicos) */
    caixa(cx - 66 - g, cy - 6 - g, 132 + 2 * g, 62 + 2 * g, 28 + g, c);
}

static void analogico(float x, float y, u8 ax, u8 ay, int ativo, int apertado, u8 ext, u32 destaque)
{
    float dx = ativo ? (ax - 128) / 127.0f * 11 : 0, dy = ativo ? (ay - 128) / 127.0f * 11 : 0;
    u32 marca;
    circulo(x, y, 23, C(0x0A0C15));
    anel(x, y, 23, 2, C(0x2E3450));
    /* quatro marcas: acendem quando o stick chegou ao fim naquela direção */
    marca = (ext & 1) ? COR_VERDE : 0x343A58; ret(x - 2, y - 21, 4, 3, C(marca));
    marca = (ext & 2) ? COR_VERDE : 0x343A58; ret(x - 2, y + 18, 4, 3, C(marca));
    marca = (ext & 4) ? COR_VERDE : 0x343A58; ret(x - 21, y - 2, 3, 4, C(marca));
    marca = (ext & 8) ? COR_VERDE : 0x343A58; ret(x + 18, y - 2, 3, 4, C(marca));
    circulo(x + dx, y + dy + 2.5f, 15, cor(0x000000, 0x60));                     /* sombra */
    circulo(x + dx, y + dy, 14, C(apertado ? destaque : 0x3A4062));
    anel(x + dx, y + dy, 10, 2, C(apertado ? mistura(destaque, 0xFFFFFF, 0.4f) : 0x2A2F4A));
    circulo(x + dx - 3, y + dy - 4, 4, cor(0xFFFFFF, 0x18));                      /* brilho */
}

static void desenha_controle(float cx, float cy, const Porta *p, int idx)
{
    u32 destaque = idx ? COR_LARANJA : COR_AZUL;
    u32 contorno = p->conectado ? mistura(destaque, 0x000000, 0.35f) : 0x30365A;
    float fx = cx + 82, fy = cy - 16, dx = cx - 82, dy = cy - 16;
    int analog = (p->modo >> 4) == 7;

    /* brilho atrás */
    if (p->conectado) {
        circulo(cx, cy + 4, 130, cor(destaque, 0x06));
        circulo(cx, cy + 4, 100, cor(destaque, 0x06));
    }

    /* gatilhos (atrás do corpo) */
    tecla_ombro(cx - 106, cy - 80, 52, 14, p, PAD_L2, P_L2, destaque, contorno);
    tecla_ombro(cx + 54, cy - 80, 52, 14, p, PAD_R2, P_R2, destaque, contorno);
    tecla_ombro(cx - 106, cy - 63, 52, 16, p, PAD_L1, P_L1, destaque, contorno);
    tecla_ombro(cx + 54, cy - 63, 52, 16, p, PAD_R1, P_R1, destaque, contorno);
    texto(cx - 128, cy - 82, 1, 2, COR_CINZA, "L2");
    texto(cx - 128, cy - 64, 1, 2, COR_CINZA, "L1");
    texto(cx + 115, cy - 82, 1, 2, COR_CINZA, "R2");
    texto(cx + 115, cy - 64, 1, 2, COR_CINZA, "R1");

    /* corpo: contorno, corpo e luz em cima */
    silhueta(cx, cy, 3, C(contorno));
    silhueta(cx, cy, 0, C(COR_CORPO));
    caixa(cx - 108, cy - 49, 216, 16, 12, cor(0xFFFFFF, 0x0A));
    degrade_v(cx - 60, cy - 50, 120, 30, cor(COR_CORPO_LUZ, 0x60), cor(COR_CORPO, 0x00));

    /* direcional */
    circulo(dx, dy, 31, C(COR_POCO));
    tecla_dpad(dx - 7.5f, dy - 25, 15, 17, p, PAD_UP, P_CIMA, 0, destaque);
    tecla_dpad(dx - 7.5f, dy + 8, 15, 17, p, PAD_DOWN, P_BAIXO, 1, destaque);
    tecla_dpad(dx - 25, dy - 7.5f, 17, 15, p, PAD_LEFT, P_ESQ, 2, destaque);
    tecla_dpad(dx + 8, dy - 7.5f, 17, 15, p, PAD_RIGHT, P_DIR, 3, destaque);
    ret(dx - 8, dy - 8, 16, 16, C(COR_TECLA));
    circulo(dx, dy, 3, C(0x1A1E30));

    /* botões de ação */
    circulo(fx, fy, 33, C(COR_POCO));
    botao_face(fx, fy - 20, p, PAD_TRIANGLE, P_TRI, COR_TRI, 0);
    botao_face(fx + 20, fy, p, PAD_CIRCLE, P_CIRC, COR_CIRC, 1);
    botao_face(fx, fy + 20, p, PAD_CROSS, P_XIS, COR_XIS, 2);
    botao_face(fx - 20, fy, p, PAD_SQUARE, P_QUAD, COR_QUAD, 3);

    /* centro: nome, SELECT, START e a luz do ANALOG */
    {
        float fs = (p->bt & PAD_SELECT) ? 1 : 0, ft = (p->bt & PAD_START) ? 1 : 0;
        caixa(cx - 33, cy - 25, 20, 8, 4, C(mistura(cor_tecla(p, PAD_SELECT), destaque, fs)));
        tri(cx + 15, cy - 27, cx + 15, cy - 15, cx + 31, cy - 21, C(mistura(cor_tecla(p, PAD_START), destaque, ft)));
        texto_centro(cx - 23, cy - 46, 1, 2, p->conectado ? 0x6A7299 : 0x3A4064, "SELECT");
        texto_centro(cx + 23, cy - 46, 1, 2, p->conectado ? 0x6A7299 : 0x3A4064, "START");
    }
    if (analog) circulo(cx, cy - 6, 8, cor(0xFF3030, 0x40));
    circulo(cx, cy - 6, 4.5f, C(analog ? 0xFF4040 : 0x3A1418));

    /* analógicos */
    analogico(cx - 36, cy + 30, p->lx, p->ly, analog, (p->bt & PAD_L3) != 0, p->extremos & 15, destaque);
    analogico(cx + 36, cy + 30, p->rx, p->ry, analog, (p->bt & PAD_R3) != 0, p->extremos >> 4, destaque);
    if (p->testados & PAD_L3) circulo(cx - 60, cy + 50, 2.5f, C(COR_VERDE));
    if (p->testados & PAD_R3) circulo(cx + 60, cy + 50, 2.5f, C(COR_VERDE));

    if (!p->conectado) {
        char s[48];
        caixa(cx - 120, cy - 12, 240, 28, 10, cor(0x05060E, 0x68));
        sprintf(s, "CONECTE UM CONTROLE NA PORTA %d", idx + 1);
        texto_centro(cx, cy - 6, 1, 2, COR_TEXTO, s);
    }
}

/* ------------------------------------------------------------------ painéis */
static const char *nome_modo(const Porta *p)
{
    switch (p->modo) {
    case 0x41: return "DIGITAL";
    case 0x73: return "ANALÓGICO";
    case 0x79: return "ANALÓGICO + PRESSÃO";
    case 0x12: return "MOUSE";
    case 0x23: return "NEGCON";
    case 0x53: return "ANALÓGICO (JOYSTICK)";
    default: return "MODO DESCONHECIDO";
    }
}

static void painel_controle(float px, float py, const Porta *p, int idx)
{
    const float W = 306, H = 296;
    u32 destaque = idx ? COR_LARANJA : COR_AZUL;
    char s[96];
    int k, total, ok_bt, ok_an;
    float cx = px + W / 2;

    caixa(px - 1, py - 1, W + 2, H + 2, 13, C(p->conectado ? mistura(destaque, COR_BORDA, 0.6f) : COR_BORDA));
    caixa(px, py, W, H, 12, C(COR_PAINEL));
    degrade_v(px + 6, py + 2, W - 12, 26, cor(destaque, 0x14), cor(destaque, 0x00));

    sprintf(s, "CONTROLE %d", idx + 1);
    texto(px + 12, py + 8, 2, 2, destaque, s);
    if (p->conectado) {
        caixa(px + W - 108, py + 7, 96, 18, 9, C(0x14402A));
        texto_centro(px + W - 60, py + 8, 1, 2, COR_VERDE, "CONECTADO");
    } else {
        caixa(px + W - 108, py + 7, 96, 18, 9, C(0x1C2036));
        texto_centro(px + W - 60, py + 8, 1, 2, COR_CINZA, "VAZIO");
    }

    desenha_controle(cx, py + 122, p, idx);

    if (!p->conectado) {
        texto_centro(cx, py + 212, 1, 2, COR_APAGADO, "Aguardando controle...");
        texto_centro(cx, py + 232, 1, 2, COR_APAGADO, "Funciona com digital, DualShock e");
        texto_centro(cx, py + 250, 1, 2, COR_APAGADO, "DualShock 2 (pressão e vibração).");
        return;
    }

    /* tipo e modo */
    sprintf(s, "%s · %s", p->tem_pressao ? "DUALSHOCK 2" : p->tem_dualshock ? "DUALSHOCK" : "CONTROLE", nome_modo(p));
    texto(px + 12, py + 204, 1, 2, COR_TEXTO, s);
    if (p->act[0] || p->act[1]) {
        float a = 0.6f + 0.4f * sinf(quadro * 0.5f);
        texto(px + W - 12 - largura("VIBRANDO", 1), py + 204, 1, 2, mistura(COR_PAINEL, destaque, a), "VIBRANDO");
    }

    /* analógicos */
    if ((p->modo >> 4) == 7)
        sprintf(s, "ESQ X%4d Y%4d     DIR X%4d Y%4d", p->lx, p->ly, p->rx, p->ry);
    else
        strcpy(s, "Analógicos desligados (modo digital)");
    texto(px + 12, py + 222, 1, 2, COR_CINZA, s);

    /* pressão dos 12 botões */
    if (p->modo == 0x79) {
        static const int ordem[12] = { P_CIMA, P_BAIXO, P_ESQ, P_DIR, P_TRI, P_CIRC, P_XIS, P_QUAD, P_L1, P_R1, P_L2, P_R2 };
        for (k = 0; k < 12; k++) {
            float bx = px + 14 + k * 24, by = py + 242, h = p->p[ordem[k]] / 255.0f * 20, icx = bx + 8;
            ret(bx, by, 16, 20, C(0x161A2E));
            if (h > 0) degrade_v(bx, by + 20 - h, 16, h, C(mistura(destaque, 0xFFFFFF, 0.5f)), C(destaque));
            if (k < 4) seta(icx, py + 270, 4, k, C(COR_CINZA));
            else if (k == 4) sim_triangulo(icx, py + 271, 4.5f, 1.5f, C(COR_TRI));
            else if (k == 5) sim_circulo(icx, py + 270, 4.5f, 1.5f, C(COR_CIRC));
            else if (k == 6) sim_xis(icx, py + 270, 3.5f, 1.5f, C(COR_XIS));
            else if (k == 7) sim_quadrado(icx, py + 270, 4, 1.5f, C(COR_QUAD));
            else texto_centro(icx, py + 264, 1, 2, COR_CINZA, k == 8 ? "L1" : k == 9 ? "R1" : k == 10 ? "L2" : "R2");
        }
    } else {
        texto(px + 12, py + 244, 1, 2, COR_APAGADO, p->tem_pressao ? "Pressão: aperte ANALOG para ligar"
                                                                    : "Pressão: este controle não tem");
        texto(px + 12, py + 262, 1, 2, COR_APAGADO, p->tem_motor ? "Vibração: SELECT+L1 / SELECT+R1"
                                                                 : "Vibração: este controle não tem");
    }

    /* progresso */
    /* controle sem DualShock: 14 botões (sem L3/R3) e sem analógicos */
    total = p->tem_dualshock ? 16 : 14;
    ok_bt = conta_bits(p->testados & (p->tem_dualshock ? 0xFFFF : (u16)~(PAD_L3 | PAD_R3)));
    ok_an = conta_bits(p->extremos);
    {
        float t = p->tem_dualshock ? (ok_bt + ok_an) / 24.0f : ok_bt / 14.0f, bx = px + 180, bw = W - 192;
        if (ok_bt == total && (ok_an == 8 || !p->tem_dualshock)) {
            texto(px + 12, py + 279, 1, 2, COR_VERDE, "TUDO TESTADO: OK!");
            t = 1;
        } else {
            if (p->tem_dualshock) sprintf(s, "BOTÕES %d/16 · ANALÓG. %d/8", ok_bt, ok_an);
            else sprintf(s, "BOTÕES %d/14", ok_bt);
            texto(px + 12, py + 279, 1, 2, COR_TEXTO, s);
        }
        caixa(bx, py + 284, bw, 8, 4, C(0x161A2E));
        if (t > 0) caixa(bx, py + 284, bw * t, 8, 4, C(t >= 1 ? COR_VERDE : destaque));
    }
}

static void icone_cartao(float x, float y, const Cartao *m)
{
    u32 c = !m->presente ? 0x22273C : m->tipo == MC_TYPE_PS2 ? 0x2F5E9A : 0x6A6E80;
    caixa(x - 2, y - 2, 34, 46, 5, C(m->presente ? mistura(c, 0xFFFFFF, 0.3f) : 0x2C3250));
    caixa(x, y, 30, 42, 4, C(c));
    ret(x + 4, y + 4, 22, 14, cor(0xFFFFFF, m->presente ? 0x30 : 0x10));
    ret(x + 6, y + 38, 18, 2, cor(0x000000, 0x40));
    if (m->presente) texto_centro(x + 15, y + 21, 1, 2, 0xFFFFFF, m->tipo == MC_TYPE_PS2 ? "PS2" : "PS1");
}

static void painel_cartao(float px, float py, const Cartao *m, int idx)
{
    const float W = 306, H = 60;
    char s[96], n[16];
    caixa(px - 1, py - 1, W + 2, H + 2, 11, C(COR_BORDA));
    caixa(px, py, W, H, 10, C(COR_PAINEL));
    icone_cartao(px + 12, py + 9, m);
    sprintf(s, "MEMORY CARD %d", idx + 1);
    texto(px + 54, py + 6, 1, 2, COR_DOURADO, s);

    if (!m->presente) {
        strcpy(s, "Sem memory card no slot");
    } else if (m->tipo == MC_TYPE_PS2 && !m->formatado) {
        strcpy(s, "PS2 · NÃO FORMATADO");
    } else if (m->tipo == MC_TYPE_PS2) {
        milhar(n, m->livre);
        if (m->saves >= 0) sprintf(s, "PS2 · %s KB livres · %d saves", n, m->saves);
        else sprintf(s, "PS2 · %s KB livres", n);
    } else if (m->tipo == MC_TYPE_PSX) {
        strcpy(s, m->formatado ? "Cartão de PS1 (formatado)" : "Cartão de PS1 (não formatado)");
    } else {
        sprintf(s, "Cartão tipo %d", m->tipo);
    }
    texto(px + 54, py + 24, 1, 2, m->presente ? COR_TEXTO : COR_APAGADO, s);

    if (m->teste == 1) {
        sprintf(s, "TESTE OK · grava %d KB/s · lê %d KB/s", m->kbs_grava, m->kbs_le);
        texto(px + 54, py + 42, 1, 2, COR_VERDE, s);
    } else if (m->teste == -1) {
        sprintf(s, "FALHOU: %s", m->msg);
        texto(px + 54, py + 42, 1, 2, COR_VERMELHO, s);
    } else if (m->teste == 2) {
        texto(px + 54, py + 42, 1, 2, COR_LARANJA, m->msg);
    } else if (m->presente && m->tipo == MC_TYPE_PS2 && m->formatado) {
        texto(px + 54, py + 42, 1, 2, COR_APAGADO, "SELECT+TRIÂNGULO: testar");
    }
}

static void fundo(void)
{
    int k;
    degrade_v(0, -OY, 640, 448 + 2 * OY, C(COR_FUNDO1), C(COR_FUNDO2));
    /* linhas de grade bem fracas */
    for (k = 0; k < 640; k += 32) ret(k, 44, 1, 404, cor(0x5A6AC0, 0x06));
    for (k = 48; k < 448; k += 32) ret(0, k, 640, 2, cor(0x5A6AC0, 0x06));
}

static void cabecalho(void)
{
    const char *direita = "PS2 · " VERSAO;
    texto(16, 7, 2, 3, COR_DOURADO, "RETROGAMES");
    texto(150, 13, 1, 2, COR_TEXTO, "TESTADOR DE CONTROLES E MEMORY CARD");
    texto(624 - largura(direita, 1), 13, 1, 2, COR_CINZA, direita);
    degrade_h(16, 36, 304, 2, C(COR_DOURADO), cor(COR_DOURADO, 0x20));
    degrade_h(320, 36, 304, 2, cor(COR_DOURADO, 0x20), cor(COR_DOURADO, 0x00));
}

static void rodape(void)
{
    texto_centro(320, 422, 1, 2, COR_CINZA,
                 "SELECT+L1/R1: vibrar · SELECT+TRIÂNGULO: testar memory cards · SELECT+START (segure): zerar");
}

static void desenha_tela(int testando)
{
    fundo();
    cabecalho();
    painel_controle(10, 46, &P[0], 0);
    painel_controle(324, 46, &P[1], 1);
    painel_cartao(10, 350, &M[0], 0);
    painel_cartao(324, 350, &M[1], 1);
    rodape();
    if (testando) {
        caixa(0, -OY, 640, 448 + 2 * OY, 0, cor(0x000000, 0x50));
        caixa(150, 180, 340, 70, 14, C(COR_DOURADO));
        caixa(153, 183, 334, 64, 12, C(COR_PAINEL));
        texto_centro(320, 194, 2, 2, COR_DOURADO, "TESTANDO MEMORY CARDS");
        texto_centro(320, 220, 1, 2, COR_TEXTO, "Gravando e lendo 32 KB. Não tire o cartão.");
    }
}

static void mostra(int testando)
{
    desenha_tela(testando);
    gsKit_queue_exec(gs);
    gsKit_sync_flip(gs);
}

/* ------------------------------------------------------------------ início */
static void carrega(const char *nome, void *irx, unsigned tam)
{
    int r = 0, id = SifExecModuleBuffer(irx, tam, 0, NULL, &r);
    printf("testador: %s id %d res %d\n", nome, id, r);
}

static void inicia_iop(int reiniciar)
{
    SifInitRpc(0);
    if (reiniciar) {
        while (!SifIopReset("", 0)) {}
        while (!SifIopSync()) {}
        SifInitRpc(0);
    }
    sbv_patch_enable_lmb();
    sbv_patch_disable_prefix_check();
    carrega("sio2man", sio2man_irx, size_sio2man_irx);
    carrega("padman", padman_irx, size_padman_irx);
    carrega("mcman", mcman_irx, size_mcman_irx);
    carrega("mcserv", mcserv_irx, size_mcserv_irx);
}

static void inicia_video(void)
{
    gs = gsKit_init_global_custom(GS_RENDER_QUEUE_OS_POOLSIZE * 4, GS_RENDER_QUEUE_PER_POOLSIZE);
    gs->PSM = GS_PSM_CT32;
    gs->PSMZ = GS_PSMZ_16S;
    gs->ZBuffering = GS_SETTING_OFF;
    gs->DoubleBuffering = GS_SETTING_ON;
    gs->PrimAlphaEnable = GS_SETTING_ON;
    gs->Interlace = GS_INTERLACED;
    gs->Field = GS_FIELD;
    gs->Width = 640;
    gs->Height = (gs->Mode == GS_MODE_PAL) ? 512 : 448;
    OY = (gs->Height - 448) / 2.0f;

    dmaKit_init(D_CTRL_RELE_OFF, D_CTRL_MFD_OFF, D_CTRL_STS_UNSPEC, D_CTRL_STD_OFF, D_CTRL_RCYC_8, 1 << DMA_CHANNEL_GIF);
    dmaKit_chan_init(DMA_CHANNEL_GIF);

    gsKit_set_primalpha(gs, GS_SETREG_ALPHA(0, 1, 0, 1, 0), 0);
    gsKit_init_screen(gs);
    gsKit_mode_switch(gs, GS_ONESHOT);
    gsKit_set_test(gs, GS_ZTEST_OFF);
}

int main(int argc, char *argv[])
{
    int i, vindo_do_ps2link = argc > 0 && argv[0] && strncmp(argv[0], "host", 4) == 0;

    inicia_iop(!vindo_do_ps2link);
    mcInit(MC_TYPE_XMC);
    padInit(0);
    for (i = 0; i < 2; i++) {
        P[i].aberta = padPortOpen(i, 0, padbuf[i]) != 0;
        P[i].lx = P[i].ly = P[i].rx = P[i].ry = 128;
        printf("testador: porta %d %s\n", i + 1, P[i].aberta ? "aberta" : "NAO abriu");
    }

    inicia_video();
    tabelas();
    cria_fonte();

    atualiza_cartao(0);
    atualiza_cartao(1);

    for (;;) {
        quadro++;
        le_porta(0);
        le_porta(1);
        /* cada slot é consultado uma vez por segundo, em quadros diferentes */
        if (quadro % 60 == 0) atualiza_cartao(0);
        if (quadro % 60 == 30) atualiza_cartao(1);

        if (pedir_teste) {
            pedir_teste = 0;
            mostra(1);
            mostra(1);           /* os dois buffers com o aviso antes de travar no cartão */
            for (i = 0; i < 2; i++) {
                atualiza_cartao(i);
                teste_cartao(i);
            }
            for (i = 0; i < 2; i++) {
                int t = M[i].teste, kg = M[i].kbs_grava, kl = M[i].kbs_le;
                char msg[64];
                strcpy(msg, M[i].msg);
                int saves = M[i].saves;
                atualiza_cartao(i);       /* espaço livre de novo, mantendo o resultado */
                if (M[i].presente && M[i].saves == saves) {   /* o mesmo cartão continua no slot */
                    M[i].teste = t; M[i].kbs_grava = kg; M[i].kbs_le = kl;
                    strcpy(M[i].msg, msg);
                }
            }
        }
        mostra(0);
    }
    return 0;
}
