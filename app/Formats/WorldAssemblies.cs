namespace ZL;

internal sealed record WorldAssembly(string Id, string Name, string Game, string Region, string? Groups = null,
    string[]? Sections = null);

internal sealed class WorldAssemblies(GameLibrary games)
{
    private static readonly WorldAssembly[] Underground =
    [
        new("ug2-l4rb", "空港 滑走路", "ug2", "L4RB", "A"),
        new("ug2-l4rb-b", "独立コース L4RB-B", "ug2", "L4RB", "B"),
        new("ug2-l4rb-c", "独立コース L4RB-C", "ug2", "L4RB", "C"),
        new("ug2-l4rc", "独立サーキット L4RC-C", "ug2", "L4RC", "C"),
        new("ug2-l4rc-a", "独立コース L4RC-A", "ug2", "L4RC", "A"),
        new("ug2-l4rc-b", "独立コース L4RC-B", "ug2", "L4RC", "B"),
        new("ug2-l4rf", "独立サーキット L4RF-A", "ug2", "L4RF", "A"),
        new("ug2-l4rf-c", "独立コース L4RF-C", "ug2", "L4RF", "C"),
        new("ug2-l4rg", "空港 サーキット", "ug2", "L4RG", "RS"),
        new("ug2-l4rg-a", "独立コース L4RG-A", "ug2", "L4RG", "A"),
        new("ug2-l4rh", "ミニサーキット L4RH", "ug2", "L4RH"),
        new("ug2-l4rr", "ミニサーキット L4RR", "ug2", "L4RR")
    ];
    // Stock L5RA separates these tracks in CARP. Page membership follows the
    // original file's section centers and includes the trackside scenery pages.
    private static readonly WorldAssembly[] Carbon =
    [
        new("carbon-san-juan", "San Juan", "carbon", "L5RA", Sections: [
            "K16", ..Enumerable.Range(41, 32).Select(i => "K" + i)]),
        Canyon("p-west", "峠 P西", "P13 P14 P16 P18 P20 P22 P53 P54 P55 P56 P57 P58 P59 P60 P61 P62 P63 P64"),
        Canyon("p-east", "峠 P東", "P1 P2 P4 P6 P7 P9 P41 P42 P43 P44 P45 P46 P47 P48 P49 P50 P52"),
        Canyon("q-east", "峠 Q東", "Q2 Q3 Q4 Q5 Q6 Q7 Q8 Q29 Q41 Q42 Q43 Q44 Q45 Q46 Q47 Q48 Q69"),
        Canyon("q-west", "峠 Q西", "Q10 Q14 Q15 Q17 Q18 Q19 Q20 Q21 Q22 Q23 Q26 Q27 Q50 Q51 Q52 Q53 Q54 Q55 Q56 Q57 Q58 Q59 Q60 Q61 Q62 Q63 Q64 Q65 Q66 Q67 Q68"),
        Canyon("r-east", "峠 R東", "R8 R9 R10 R11 R12 R13 R14 R48 R49 R50 R51 R52 R53 R54"),
        Canyon("r-north", "峠 R北", "Q9 Q49 R16 R17 R18 R19 R20 R21 R22 R23 R25 R26 R56 R57 R58 R59 R60 R61 R62 R63 R65 R66"),
        Canyon("s-west", "峠 S西", "S20 S21 S22 S23 S24 S25 S26 S27 S28 S29 S31 S32 S33 S34 S56 S57 S58 S59 S60 S61 S62 S63 S64 S65 S66 S67 S68 S69 S70 S71 S72 S73 S74"),
        Canyon("s-east", "峠 S東", "S9 S10 S11 S12 S13 S14 S15 S49 S50 S51 S52 S53 S54 S55"),
        Canyon("s-south", "峠 S南", "R27 R28 R29 R67 R68 R69 S1 S2 S3 S4 S5 S6 S36 S37 S38 S39 S41 S42 S43 S44 S45 S46 S48 S76 S77 S78 S79"),
        Canyon("t-south", "峠 T南", "T1 T2 T3 T4 T5 T6 T7 T8 T9 T38 T41 T42 T43 T44 T45 T46 T47 T48 T49 T78"),
        Canyon("t51", "独立コース T51", "T51"),
        new("carbon-l5rb", "独立シーン L5RB", "carbon", "L5RB")
    ];

    private static WorldAssembly Canyon(string id, string name, string sections) =>
        new("carbon-" + id, name, "carbon", "L5RA", Sections: sections.Split(' '));

    private IEnumerable<(WorldAssembly Entry, string Layout, string Stream)> Locate()
    {
        foreach (string game in new[] { "ug2", "carbon" })
        {
            if (games.Locate(GameLibrary.Get(game)) is not string source) continue;
            string folder = Path.GetDirectoryName(source)!;
            var regions = game == "carbon" ? Carbon : Underground;
            foreach (var entry in regions)
            {
                string layout = Path.Combine(folder, entry.Region + ".BUN");
                string stream = Path.Combine(folder, "STREAM" + entry.Region + ".BUN");
                if (File.Exists(layout) && File.Exists(stream)) yield return (entry, layout, stream);
            }
        }
    }

    public object List() => Locate().Select(item => new {
        id = item.Entry.Id, name = item.Entry.Name, game = item.Entry.Game, region = item.Entry.Region
    }).ToArray();

    public MwWorld Open(string? id)
    {
        var descriptor = Locate().FirstOrDefault(item => item.Entry.Id == id);
        if (descriptor.Entry == null) throw new FileNotFoundException("アセンブリの参照元を設定で登録してください。");
        var source = new MwSource(descriptor.Stream, new FileInfo(descriptor.Stream).Length,
            Ug2: descriptor.Entry.Game == "ug2", Carbon: descriptor.Entry.Game == "carbon", Region: descriptor.Entry.Region,
            AssemblyGroups: descriptor.Entry.Groups, AssemblySections: descriptor.Entry.Sections);
        return new MwWorld(Files.ReadFile(descriptor.Layout, 64 << 20), source);
    }
}
