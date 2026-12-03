#!/usr/bin/env python3
# Rewrites a webOS .ipk so every file in it is owned by root (uid/gid 0, no
# user/group names), as the 2.0.8 .ipk from the Mac build was.
#
# Why: the newer @webos-tools/cli ares-package keeps the uid of the machine
# that built it. On GitHub Actions that is "runner" (1001), and on an LG C3
# with webOS 11 (2.0.9 log) the app could not open any of its own art/ or
# fonts/ files: "[tex] decode falhou (Couldn't open .../art/icones/...)
# tam=-1", "fonte Inter indisponivel", "[espaco] arte=0.0". An .ipk that is
# already root-owned comes out with the same file list, modes, times and data.
#
# Usage: ipk-dono-root.py pacote.ipk   (rewrites it in place; exit 1 on error)
import gzip, io, os, sys, tarfile

def ler_ar(dados):
    if dados[:8] != b"!<arch>\n":
        raise SystemExit("ipk-dono-root: nao e um arquivo ar: " + sys.argv[1])
    p, membros = 8, []
    while p < len(dados):
        cab = dados[p:p + 60]
        tam = int(cab[48:58])
        membros.append([cab, dados[p + 60:p + 60 + tam]])
        p += 60 + tam + (tam & 1)
    return membros

def raiz(tgz):
    entrada = tarfile.open(fileobj=io.BytesIO(tgz), mode="r:gz")
    saida_bytes = io.BytesIO()
    with gzip.GzipFile(fileobj=saida_bytes, mode="wb", mtime=0) as gz:
        with tarfile.open(fileobj=gz, mode="w", format=tarfile.USTAR_FORMAT) as saida:
            for m in entrada.getmembers():
                m.uid = m.gid = 0
                m.uname = m.gname = ""
                saida.addfile(m, entrada.extractfile(m) if m.isfile() else None)
    return saida_bytes.getvalue()

def conferir(tgz, original):
    novo = {m.name: m for m in tarfile.open(fileobj=io.BytesIO(tgz), mode="r:gz").getmembers()}
    velho = {m.name: m for m in tarfile.open(fileobj=io.BytesIO(original), mode="r:gz").getmembers()}
    if novo.keys() != velho.keys():
        raise SystemExit("ipk-dono-root: a lista de arquivos mudou")
    for nome, m in novo.items():
        v = velho[nome]
        if m.uid or m.gid or m.uname or m.gname:
            raise SystemExit("ipk-dono-root: ainda nao e root: " + nome)
        if (m.mode, m.size, m.type, m.mtime) != (v.mode, v.size, v.type, v.mtime):
            raise SystemExit("ipk-dono-root: modo/tamanho/data mudou: " + nome)

def main():
    caminho = sys.argv[1]
    with open(caminho, "rb") as f:
        membros = ler_ar(f.read())
    nomes = [c[:16].decode().strip().rstrip("/") for c, _ in membros]
    if nomes != ["debian-binary", "control.tar.gz", "data.tar.gz"]:
        raise SystemExit("ipk-dono-root: membros inesperados: %s" % nomes)
    trocados = 0
    for item in membros[1:]:
        novo = raiz(item[1])
        conferir(novo, item[1])
        item[1] = novo
        trocados += 1
    out = io.BytesIO()
    out.write(b"!<arch>\n")
    for cab, corpo in membros:
        # Same name/time/owner/mode fields as ares-package wrote; new size only.
        out.write(cab[:48] + str(len(corpo)).ljust(10).encode() + cab[58:60])
        out.write(corpo)
        if len(corpo) & 1:
            out.write(b"\n")
    tmp = caminho + ".root"
    with open(tmp, "wb") as f:
        f.write(out.getvalue())
    os.replace(tmp, caminho)
    print("    dono: root (0/0) em control.tar.gz e data.tar.gz")

main()
