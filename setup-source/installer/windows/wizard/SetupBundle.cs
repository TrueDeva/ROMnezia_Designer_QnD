using System.IO.Compression;
using System.Reflection;
using System.Security.Cryptography;
using System.Text.Json;

namespace Romnezia.Setup;

/// <summary>The self-contained launcher expands only its own verified payload into a private session.</summary>
internal sealed class SetupBundle : IDisposable
{
    internal string Root { get; }
    internal string? Manifest { get; }
    private readonly string? scratch;
    internal bool Embedded => scratch is not null;

    private SetupBundle(string root, string? manifest, string? scratch)
    {
        Root = root;
        Manifest = manifest;
        this.scratch = scratch;
    }

    internal static SetupBundle Open()
    {
        using var resource = Assembly.GetExecutingAssembly().GetManifestResourceStream("Qnd.Setup.Payload");
        if (resource is null)
        {
            var directory = AppContext.BaseDirectory;
            var looseManifest = Path.Combine(directory, "payload-manifest.json");
            return new SetupBundle(directory, File.Exists(looseManifest) ? looseManifest : null, null);
        }

        var local = Environment.GetFolderPath(Environment.SpecialFolder.LocalApplicationData);
        var parent = Path.Combine(local, "Gehenna2035", "ROMneziaDesignerQnD", "SetupSessions");
        Directory.CreateDirectory(parent);
        var root = Path.Combine(parent, Guid.NewGuid().ToString("N"));
        Directory.CreateDirectory(root);
        var manifest = Path.Combine(root, "payload-manifest.json");
        var bundle = new SetupBundle(root, manifest, root);
        try
        {
            using var archive = new ZipArchive(resource, ZipArchiveMode.Read);
            var record = archive.GetEntry("payload-manifest.json")
                ?? throw new InvalidDataException("Setup is missing its payload manifest.");
            using var manifestStream = record.Open();
            using var document = JsonDocument.Parse(manifestStream);
            var files = document.RootElement.GetProperty("files");
            if (document.RootElement.GetProperty("schema").GetInt32() != 1)
                throw new InvalidDataException("Setup cannot read this payload version.");
            var expectedVersion = Assembly.GetExecutingAssembly().GetName().Version!.ToString(3);
            if (document.RootElement.GetProperty("version").GetString() != expectedVersion)
                throw new InvalidDataException("Setup contains a payload for a different version.");
            var expectedEntries = files.EnumerateObject().Count() + 1;
            if (archive.Entries.Count != expectedEntries)
                throw new InvalidDataException("Setup contains an incomplete payload.");
            long remaining = 600_000_000;
            foreach (var file in files.EnumerateObject())
            {
                var entry = archive.GetEntry(file.Name)
                    ?? throw new InvalidDataException("Setup contains an incomplete payload.");
                if (entry.Length > remaining)
                    throw new InvalidDataException("Setup contains an oversized payload.");
                remaining -= entry.Length;
                var destination = Path.GetFullPath(Path.Combine(root, file.Name));
                if (!destination.StartsWith(Path.EndsInDirectorySeparator(root) ? root : root + Path.DirectorySeparatorChar,
                                            StringComparison.OrdinalIgnoreCase) || file.Name.Contains(':'))
                    throw new InvalidDataException("Setup contains an invalid payload path.");
                Directory.CreateDirectory(Path.GetDirectoryName(destination)!);
                using var input = entry.Open();
                using var output = new FileStream(destination, FileMode.CreateNew, FileAccess.ReadWrite, FileShare.None);
                input.CopyTo(output);
                output.Position = 0;
                if (!Convert.ToHexString(SHA256.HashData(output)).Equals(file.Value.GetString(),
                                                                        StringComparison.OrdinalIgnoreCase))
                    throw new InvalidDataException($"Setup could not verify {entry.Name}.");
            }
            File.WriteAllText(manifest, document.RootElement.GetRawText());
            return bundle;
        }
        catch
        {
            bundle.Dispose();
            throw;
        }
    }

    public void Dispose()
    {
        if (scratch is null) return;
        try { Directory.Delete(scratch, recursive: true); }
        catch (IOException) { }
        catch (UnauthorizedAccessException) { }
    }
}
