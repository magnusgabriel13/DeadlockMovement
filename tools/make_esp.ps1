param([string]$Out = (Join-Path $PSScriptRoot "..\dist\DeadlockMovement.esp"))
# Gera DeadlockMovement.esp (ESL-flagged) sem Creation Kit:
#  - poder "Deadlock Movement Perk Tree" (abre a árvore do Custom Skills Framework via DLL)
#  - 5 perks sem requisito de nível (efeitos implementados na DLL)
#  - feitiço de buff do Arcane Surge (-30% custo de magia por 10 s, via *Modifier das escolas)
#  - globais exigidas pelo Custom Skills Framework
Add-Type -TypeDefinition @"
using System;
using System.IO;
using System.Text;
using System.Collections.Generic;

public class Esp {
    static Encoding Cp = Encoding.GetEncoding(1252);
    public static byte[] Sub(string tag, byte[] data) {
        var ms = new MemoryStream(); var w = new BinaryWriter(ms);
        w.Write(Encoding.ASCII.GetBytes(tag)); w.Write((ushort)data.Length); w.Write(data); return ms.ToArray();
    }
    public static byte[] Str(string tag, string s) { var b = Cp.GetBytes(s); var d = new byte[b.Length + 1]; Array.Copy(b, d, b.Length); return Sub(tag, d); }
    public static byte[] U32(string tag, uint v) { return Sub(tag, BitConverter.GetBytes(v)); }
    public static byte[] F32(string tag, float v) { return Sub(tag, BitConverter.GetBytes(v)); }
    public static byte[] Raw(string tag, params byte[] b) { return Sub(tag, b); }
    public static byte[] Cat(params byte[][] parts) { var ms = new MemoryStream(); foreach (var p in parts) ms.Write(p, 0, p.Length); return ms.ToArray(); }

    public static byte[] Record(string type, uint formID, uint flags, byte[] data) {
        var ms = new MemoryStream(); var w = new BinaryWriter(ms);
        w.Write(Encoding.ASCII.GetBytes(type)); w.Write((uint)data.Length); w.Write(flags); w.Write(formID);
        w.Write((uint)0); w.Write((ushort)44); w.Write((ushort)0); w.Write(data); return ms.ToArray();
    }
    public static byte[] Group(string label, List<byte[]> recs) {
        var body = Cat(recs.ToArray());
        var ms = new MemoryStream(); var w = new BinaryWriter(ms);
        w.Write(Encoding.ASCII.GetBytes("GRUP")); w.Write((uint)(body.Length + 24)); w.Write(Encoding.ASCII.GetBytes(label));
        w.Write((uint)0); w.Write((ushort)0); w.Write((ushort)0); w.Write((uint)0); w.Write(body); return ms.ToArray();
    }

    const uint M = 0x01000000;  // índice do próprio plugin (1 master)

    static byte[] Glob(uint id, string edid, char type, float v) {
        return Record("GLOB", M | id, 0, Cat(Str("EDID", edid), Raw("FNAM", (byte)type), F32("FLTV", v)));
    }

    // MGEF DATA (152 bytes)
    static byte[] MgefData(uint flags, uint archetype, int primaryAV, uint castType, uint delivery) {
        var d = new byte[152];
        BitConverter.GetBytes(flags).CopyTo(d, 0);
        BitConverter.GetBytes(-1).CopyTo(d, 12);  // magic skill
        BitConverter.GetBytes(-1).CopyTo(d, 16);  // resist
        BitConverter.GetBytes(archetype).CopyTo(d, 64);
        BitConverter.GetBytes(primaryAV).CopyTo(d, 68);
        BitConverter.GetBytes(castType).CopyTo(d, 80);
        BitConverter.GetBytes(delivery).CopyTo(d, 84);
        BitConverter.GetBytes(-1).CopyTo(d, 88);  // second AV
        return d;
    }
    static byte[] Mgef(uint id, string edid, string name, string desc, byte[] data) {
        return Record("MGEF", M | id, 0, Cat(Str("EDID", edid), Str("FULL", name), Sub("DATA", data), Str("DNAM", desc)));
    }
    static byte[] Spit(uint flags, uint type, uint castType, uint delivery) {
        var d = new byte[36];
        BitConverter.GetBytes(flags).CopyTo(d, 4);
        BitConverter.GetBytes(type).CopyTo(d, 8);
        BitConverter.GetBytes(castType).CopyTo(d, 16);
        BitConverter.GetBytes(delivery).CopyTo(d, 20);
        return d;
    }
    static byte[] Efit(float mag, uint area, uint dur) {
        var d = new byte[12]; BitConverter.GetBytes(mag).CopyTo(d, 0); BitConverter.GetBytes(area).CopyTo(d, 4); BitConverter.GetBytes(dur).CopyTo(d, 8); return d;
    }
    static byte[] Perk(uint id, string edid, string name, string desc) {
        // DATA: trait 0, level 0, ranks 1, playable 1, hidden 0. Sem condições = sem requisito.
        return Record("PERK", M | id, 0, Cat(Str("EDID", edid), Str("FULL", name), Str("DESC", desc), Raw("DATA", 0, 0, 1, 1, 0)));
    }

    public static void Build(string outPath) {
        var globs = new List<byte[]> {
            Glob(0x800, "DM_PerkLevel", 's', 1f),
            Glob(0x801, "DM_PerkRatio", 'f', 0f),
            Glob(0x802, "DM_PerkLegendary", 'f', 0f),
            Glob(0x803, "DM_PerkShowLevelup", 'f', 0f),
            Glob(0x804, "DM_PerkOpenMenu", 'f', 0f),
            Glob(0x805, "DM_PerkReload", 'f', 0f),
        };
        var mgefs = new List<byte[]> {
            // poder: Script sem script, fire-and-forget, self; NoHitEvent|NoDuration|NoMagnitude|NoArea
            Mgef(0x810, "DM_PerkTreeEffect", "Deadlock Movement Perk Tree", "Abre a árvore de perks do Deadlock Movement.", MgefData(0x0E10, 1, -1, 1, 0)),
            // Arcane Surge: Value Modifier (Recover) nas 5 escolas: X% de desconto no custo
            Mgef(0x811, "DM_ArcaneSurgeAlt", "Arcane Surge", "Magias de Alteração custam <mag>% menos.", MgefData(0x2, 0, 108, 1, 0)),
            Mgef(0x812, "DM_ArcaneSurgeCon", "Arcane Surge", "Magias de Conjuração custam <mag>% menos.", MgefData(0x2, 0, 109, 1, 0)),
            Mgef(0x813, "DM_ArcaneSurgeDes", "Arcane Surge", "Magias de Destruição custam <mag>% menos.", MgefData(0x2, 0, 110, 1, 0)),
            Mgef(0x814, "DM_ArcaneSurgeIll", "Arcane Surge", "Magias de Ilusão custam <mag>% menos.", MgefData(0x2, 0, 111, 1, 0)),
            Mgef(0x815, "DM_ArcaneSurgeRes", "Arcane Surge", "Magias de Restauração custam <mag>% menos.", MgefData(0x2, 0, 112, 1, 0)),
        };
        var spells = new List<byte[]> {
            Record("SPEL", M | 0x820, 0, Cat(
                Str("EDID", "DM_PerkTreePower"), Raw("OBND", new byte[12]), Str("FULL", "Deadlock Movement Perk Tree"),
                U32("ETYP", 0x00025BEE), Str("DESC", "Abre a árvore de perks do Deadlock Movement."),
                Sub("SPIT", Spit(0, 3, 1, 0)),  // lesser power, fire-and-forget, self
                U32("EFID", M | 0x810), Sub("EFIT", Efit(0, 0, 0)))),
            Record("SPEL", M | 0x821, 0, Cat(
                Str("EDID", "DM_ArcaneSurgeBuff"), Raw("OBND", new byte[12]), Str("FULL", "Arcane Surge"),
                U32("ETYP", 0x00013F44), Str("DESC", ""),
                Sub("SPIT", Spit(1, 0, 1, 0)),  // spell, custo manual 0, fire-and-forget, self
                U32("EFID", M | 0x811), Sub("EFIT", Efit(30, 0, 10)),
                U32("EFID", M | 0x812), Sub("EFIT", Efit(30, 0, 10)),
                U32("EFID", M | 0x813), Sub("EFIT", Efit(30, 0, 10)),
                U32("EFID", M | 0x814), Sub("EFIT", Efit(30, 0, 10)),
                U32("EFID", M | 0x815), Sub("EFIT", Efit(30, 0, 10)))),
        };
        var perks = new List<byte[]> {
            Perk(0x830, "DM_PerkExtraStamina", "Extra Stamina", "+1 carga máxima na barra de estamina de movimento."),
            Perk(0x831, "DM_PerkKineticDash", "Kinetic Dash", "Cada pulo avançado deixa suas animações de ataque e de conjuração 30% mais rápidas por 10 segundos."),
            Perk(0x832, "DM_PerkStaminaMastery1", "Stamina Mastery I", "+1 carga máxima na barra de estamina de movimento."),
            Perk(0x833, "DM_PerkArcaneSurge", "Arcane Surge", "Cada pulo avançado recupera 50 de magia e deixa suas magias 30% mais baratas por 10 segundos."),
            Perk(0x835, "DM_PerkFrostSurfer", "Frost Surfer", "Durante o Arcane Surge, Queimadura de Gelo (Frostbite) não gasta magia. Deslizar sobre campos de gelo dobra a velocidade do slide."),
            Perk(0x834, "DM_PerkStaminaMastery2", "Stamina Mastery II", "Estamina de movimento recupera 50% mais rápido; dashes, pulos avançados e slides ficam 25% mais velozes."),
        };
        int count = globs.Count + mgefs.Count + spells.Count + perks.Count + 4;  // + grupos
        var hedr = new byte[12];
        BitConverter.GetBytes(1.71f).CopyTo(hedr, 0);
        BitConverter.GetBytes(count).CopyTo(hedr, 4);
        BitConverter.GetBytes((uint)0x900).CopyTo(hedr, 8);
        var tes4 = Record("TES4", 0, 0x200, Cat(Sub("HEDR", hedr), Str("CNAM", "DeadlockMovement"),
            Str("SNAM", "Deadlock Movement: poder e árvore de perks (Custom Skills Framework)."),
            Str("MAST", "Skyrim.esm"), Sub("DATA", new byte[8])));
        var file = Cat(tes4, Group("GLOB", globs), Group("MGEF", mgefs), Group("SPEL", spells), Group("PERK", perks));
        File.WriteAllBytes(outPath, file);
    }
}
"@
[Esp]::Build($Out)
Write-Output "ESP gerado: $Out ($((Get-Item $Out).Length) bytes)"
