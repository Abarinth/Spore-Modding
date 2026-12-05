using System;
using System.Collections.Generic;
using System.Diagnostics;
using System.Globalization;
using System.IO;
using System.Linq;
using System.Runtime.InteropServices;
using System.Text;
using System.Text.RegularExpressions;
using System.Threading;
using System.Windows.Forms;

internal static partial class Reporter
{
    // Spore leaves files beginning with Exception Report in the game folder
    private const string ExceptionSuffix = " exception.txt";
    private const string DumpSuffix = " minidump.mdmp";

    [DllImport("kernel32.dll")]
    private static extern uint WaitForSingleObject(IntPtr handle, uint milliseconds);

    [DllImport("kernel32.dll")]
    private static extern bool GetExitCodeProcess(IntPtr handle, out uint code);

    [DllImport("kernel32.dll")]
    private static extern bool GetProcessTimes(IntPtr handle, out long creation, out long exit,
        out long kernel, out long user);

    [DllImport("kernel32.dll")]
    private static extern bool CloseHandle(IntPtr handle);

    [DllImport("user32.dll")]
    private static extern bool SetForegroundWindow(IntPtr window);

    [DllImport("user32.dll")]
    private static extern IntPtr GetForegroundWindow();

    private sealed class Module
    {
        public uint Base;
        public uint Size;
        public string Name;
    }

    // Example from [Modules]: base 0x00400000 size 0x00100000 "SporeApp.exe"
    private static readonly Regex ModuleLine = new Regex(
        "^base 0x(?<base>[0-9a-f]+) size 0x(?<size>[0-9a-f]+).*?\"(?<name>[^\"\\\\/]+)\"",
        RegexOptions.IgnoreCase);
    // Spore's reports use 32 bit addresses
    private static readonly Regex Address = new Regex("^0x([0-9a-f]{1,8})(?:\\s|$)", RegexOptions.IgnoreCase);

    // Replace the account name in paths like C:\Users\Alice\Spore
    private static readonly Regex UserPath = new Regex(@"(?i)([A-Z]:\\Users\\)[^\\\r\n]+");
    // Keep the Computer name and User name labels, mask what comes after the colon
    private static readonly Regex MachineIdentity = new Regex(@"(?i)^(\s*(?:Computer|User) name\s*:).*$");

    [STAThread]
    private static int Main(string[] args)
    {
        bool watchSession = args.Length == 4 && args[0] == "--watch";
        try
        {
            if (watchSession)
            {
                // The DLL passes both handles when it launches the viewer
                Application.EnableVisualStyles();
                return Watch(new IntPtr(long.Parse(args[1], CultureInfo.InvariantCulture)), args[2],
                    new IntPtr(long.Parse(args[3], CultureInfo.InvariantCulture)));
            }
            if (args.Length == 3 && args[0] == "--export")
            {
                File.WriteAllText(args[2], Summarize(args[1], null, null));
                return 0;
            }
            if (args.Length == 1)
            {
                Application.EnableVisualStyles();
                string path = Path.GetFullPath(args[0]);
                ShowReport(Summarize(path, null, null, includeNative: true), Path.GetDirectoryName(path), false, path);
                return 0;
            }
            return 2;
        }
        catch (Exception)
        {
            if (watchSession)
                MessageBox.Show("Could not monitor the Spore session", "Better Crash Reports");
            else if (args.Length == 1)
                MessageBox.Show("Could not read the Spore exception report", "Better Crash Reports");
            return 1;
        }
    }

    private sealed class JournalSnapshot
    {
        public readonly string[] Activity;
        public readonly string[] Operations;

        public JournalSnapshot(string[] activity, string[] operations)
        {
            Activity = activity;
            Operations = operations;
        }
    }

    private sealed class SharedJournal : IDisposable
    {
        // Keep this in sync with the native CrashJournal header
        // Each channel has a 4 byte revision and 2 UTF16 slots of 8192 code units including the terminator
        private const int SlotChars = 8192;
        private const int SlotBytes = SlotChars * 2;
        private const int ChannelBytes = 4 + 2 * SlotBytes;
        private readonly IntPtr view;
        private string[] activity = new string[0];
        private string[] operations = new string[0];

        public SharedJournal(IntPtr mapping)
        {
            // The view is read only and survives closing the mapping handle
            try { view = MapViewOfFile(mapping, 0x0004, 0, 0, new UIntPtr(2 * ChannelBytes)); }
            finally { CloseHandle(mapping); }
        }

        public JournalSnapshot Read()
        {
            if (view != IntPtr.Zero)
            {
                activity = ReadChannel(view, activity);
                operations = ReadChannel(IntPtr.Add(view, ChannelBytes), operations);
            }
            return new JournalSnapshot(activity, operations);
        }

        private static string[] ReadChannel(IntPtr channel, string[] previous)
        {
            // If Spore keeps publishing while we copy, show the last complete snapshot
            for (int attempt = 0; attempt < 4; ++attempt)
            {
                int revision = Marshal.ReadInt32(channel);
                // The revision's low bit selects the published slot
                // Keep the slot copy between the two revision reads
                Thread.MemoryBarrier();
                IntPtr slot = IntPtr.Add(channel, 4 + (revision & 1) * SlotBytes);
                string text = Marshal.PtrToStringUni(slot, SlotChars);
                Thread.MemoryBarrier();

                // Retry if the DLL published another slot during the copy
                if (Marshal.ReadInt32(channel) != revision)
                    continue;

                int end = text.IndexOf('\0');
                if (end >= 0)
                    return text.Substring(0, end).Split(new[] { '\n' }, StringSplitOptions.RemoveEmptyEntries);
            }
            return previous;
        }

        public void Dispose()
        {
            if (view != IntPtr.Zero)
                UnmapViewOfFile(view);
        }

        [DllImport("kernel32.dll")]
        private static extern IntPtr MapViewOfFile(IntPtr mapping, uint access, uint high, uint low, UIntPtr bytes);
        [DllImport("kernel32.dll")]
        private static extern bool UnmapViewOfFile(IntPtr view);
    }

    private static int Watch(IntPtr game, string gameFolder, IntPtr mapping)
    {
        uint code;
        long creation, exit, unusedKernel, unusedUser;
        JournalSnapshot activity;
        try
        {
            using (var journal = new SharedJournal(mapping))
            {
                using (var monitor = new LiveMonitor(game, gameFolder, journal))
                    Application.Run(monitor);

                // Spore may have logged more since the last live capture
                if (WaitForSingleObject(game, 0) != 0 || !GetExitCodeProcess(game, out code) ||
                    !GetProcessTimes(game, out creation, out exit, out unusedKernel, out unusedUser))
                    throw new InvalidOperationException("Could not observe the Spore process");
                activity = journal.Read();
            }
        }
        finally { CloseHandle(game); }

        string exception;
        string report = CaptureReport(gameFolder, activity, code,
            DateTime.FromFileTimeUtc(creation), DateTime.FromFileTimeUtc(exit), out exception);
        if (report != null)
            ShowReport(report, gameFolder, true, exception);
        return 0;
    }

    private static string CaptureReport(string gameFolder, JournalSnapshot journal, uint code, DateTime start,
        DateTime end, out string exception)
    {
        exception = FindCrashFile(gameFolder, ExceptionSuffix, start, end);
        // Show the popup for a report, a dump or an NTSTATUS error with both severity bits set
        if (exception == null && (code & 0xC0000000u) != 0xC0000000u &&
            FindCrashFile(gameFolder, DumpSuffix, start, end) == null)
            return null;

        try { return Summarize(exception, code, journal, includeNative: true); }
        catch (IOException) { return Summarize(null, code, journal, includeNative: true); }
        catch (UnauthorizedAccessException) { return Summarize(null, code, journal, includeNative: true); }
    }

    private static string FindCrashFile(string folder, string suffix, DateTime start, DateTime end)
    {
        string newest = null;
        DateTime newestWrite = start;
        DateTime latestAllowed = end.AddSeconds(2); // Allow the final file timestamp to lag slightly behind exit
        foreach (string path in Directory.EnumerateFiles(folder, "Exception Report *" + suffix))
        {
            // Ignore reports created before this run
            var file = new FileInfo(path);
            if (file.CreationTimeUtc < start)
                continue;
            DateTime written = file.LastWriteTimeUtc;
            if (written >= start && written <= latestAllowed && (newest == null || written > newestWrite))
            {
                newest = file.FullName;
                newestWrite = written;
            }
        }
        return newest;
    }

    private static bool ReadAddress(string text, out uint address)
    {
        Match match = Address.Match(text);
        address = 0;
        return match.Success && uint.TryParse(match.Groups[1].Value, NumberStyles.HexNumber,
            CultureInfo.InvariantCulture, out address);
    }

    private static string Field(IEnumerable<string> section, string name)
    {
        string prefix = name + ":";
        string line = section.FirstOrDefault(value => value.StartsWith(prefix, StringComparison.OrdinalIgnoreCase));
        return line == null ? null : line.Substring(prefix.Length).Trim();
    }

    private static string Summarize(string exception, uint? code, JournalSnapshot journal, bool includeNative = false)
    {
        var sections = new Dictionary<string, List<string>>(StringComparer.OrdinalIgnoreCase);
        var nativeText = includeNative ? new StringBuilder() : null;
        // Parse Spore's section headers and redact the raw text if requested
        if (exception != null)
        {
            List<string> current = null;
            foreach (string rawLine in File.ReadLines(exception).Take(50000))
            {
                if (nativeText != null)
                    nativeText.AppendLine(MachineIdentity.Replace(rawLine, "$1 <redacted>"));
                string line = rawLine.Trim();
                if (line.StartsWith("[", StringComparison.Ordinal) && line.EndsWith("]", StringComparison.Ordinal))
                {
                    current = new List<string>();
                    sections[line] = current;
                }
                else if (current != null && line.Length > 0)
                    current.Add(line);
            }
        }

        // Use the module ranges from this run for the fault address and stack frames
        var modules = new List<Module>();
        List<string> lines;
        if (sections.TryGetValue("[Modules]", out lines))
        {
            foreach (string line in lines)
            {
                Match match = ModuleLine.Match(line);
                if (!match.Success)
                    continue;
                modules.Add(new Module {
                    Base = uint.Parse(match.Groups["base"].Value, NumberStyles.HexNumber, CultureInfo.InvariantCulture),
                    Size = uint.Parse(match.Groups["size"].Value, NumberStyles.HexNumber, CultureInfo.InvariantCulture),
                    Name = match.Groups["name"].Value
                });
            }
        }

        var frames = new List<uint>();
        if (sections.TryGetValue("[Call stack]", out lines))
        {
            foreach (string line in lines)
            {
                uint address;
                if (ReadAddress(line, out address))
                    frames.Add(address);
                // The full stack is still in Spore's original text
                if (frames.Count == 12)
                    break;
            }
        }

        var report = new StringBuilder();
        report.AppendLine("Better Crash Reports - Crash Report");
        if (code.HasValue)
            report.AppendLine("Process exit code: 0x" + code.Value.ToString("X8"));
        if (sections.TryGetValue("[Exception info]", out lines))
        {
            string date = Field(lines, "date");
            string time = Field(lines, "time");
            string type = Field(lines, "type");
            if (date != null || time != null)
                report.AppendLine("Crash time (local): " + date + " " + time);
            if (type != null)
                report.AppendLine("Exception: " + type);

            uint fault;
            if (ReadAddress(Field(lines, "address") ?? "", out fault))
            {
                Module module = FindModule(modules, fault);
                report.AppendLine("Fault location: " + DescribeAddress(module, fault));
                report.AppendLine(module != null && module.Name.EndsWith(".dll", StringComparison.OrdinalIgnoreCase)
                    ? "The fault occurred in this DLL. The underlying cause remains undetermined"
                    : "The underlying cause is undetermined");
            }
        }
        else
            report.AppendLine("No readable native exception details were available for this session");

        if (sections.TryGetValue("[System info]", out lines))
        {
            string available = Field(lines, "Free virtual memory");
            // Spore reports free virtual memory as something like "256 Mb"
            var memory = Regex.Match(available ?? "", @"^(?<mb>\d+)\s*Mb$", RegexOptions.IgnoreCase);
            int megabytes;
            if (memory.Success && int.TryParse(memory.Groups["mb"].Value, out megabytes) && megabytes <= 256)
                report.AppendLine("Low virtual address space: Spore reported " + megabytes + " MB free. The cause is still undetermined.");
        }

        if (frames.Count != 0)
        {
            report.AppendLine().AppendLine("Call stack (top frames)");
            foreach (uint address in frames)
                report.AppendLine("  " + DescribeAddress(FindModule(modules, address), address));
        }

        AppendJournal(report, journal);

        if (nativeText != null && nativeText.Length != 0)
            report.AppendLine().AppendLine("=== Spore Crash Report ===").Append(nativeText);

        // User folder names can show up anywhere in the report, including the journal
        return UserPath.Replace(report.ToString(), "$1<redacted>");
    }

    private static void AppendJournal(StringBuilder report, JournalSnapshot journal)
    {
        if (journal == null)
            return;
        AppendJournalSection(report, journal.Operations, "Recent operation starts and returns");
        AppendJournalSection(report, journal.Activity, "Recent activity");
    }

    private static void AppendJournalSection(StringBuilder report, string[] entries, string heading)
    {
        if (entries.Length == 0)
            return;
        report.AppendLine().AppendLine(heading);
        foreach (string entry in entries)
            report.AppendLine("  " + entry);
    }

    private static Module FindModule(IEnumerable<Module> modules, uint address)
    {
        // Compare the offset to avoid overflow at the end of the range
        return modules.FirstOrDefault(module => address >= module.Base && address - module.Base < module.Size);
    }

    private static string DescribeAddress(Module module, uint address)
    {
        return module == null ? "0x" + address.ToString("X8") + " (unknown module)" :
            module.Name + " + 0x" + (address - module.Base).ToString("X");
    }

    private static void ShowReport(string report, string gameFolder, bool foreground, string originalReport)
    {
        using (var window = new ReportWindow(report, gameFolder, "Spore-crash-report", foreground,
            originalReport: originalReport))
            Application.Run(window);
    }

    private sealed class ReportWindow : Form
    {
        private readonly TextBox text;
        private readonly FlowLayoutPanel findBar;
        private readonly TextBox findQuery;
        private readonly Label findStatus;
        private readonly System.Drawing.Font reportFont;
        private string reportName;

        public ReportWindow(string report, string gameFolder, string reportName, bool foreground,
            Action<string> saveDump = null, string originalReport = null)
        {
            Text = "Better Crash Reports";
            StartPosition = FormStartPosition.CenterScreen;
            ClientSize = new System.Drawing.Size(760, 500);
            MinimumSize = new System.Drawing.Size(510, 320);
            if (foreground)
            {
                // Keep the report visible even when Windows declines the foreground request
                TopMost = true;
                Activated += (sender, args) => ReleaseTopMostWhenFocused();
                Shown += (sender, args) => BringToForeground();
            }
            reportFont = new System.Drawing.Font("Consolas", 10);
            text = new TextBox {
                Multiline = true, ReadOnly = true, Dock = DockStyle.Fill,
                ScrollBars = ScrollBars.Both, WordWrap = false, HideSelection = false,
                Font = reportFont
            };

            // ctrl + f finder for searching the log text
            findBar = new FlowLayoutPanel {
                Dock = DockStyle.Top, AutoSize = true, AutoSizeMode = AutoSizeMode.GrowAndShrink,
                Padding = new Padding(6), Visible = false
            };
            findQuery = new TextBox { Width = 180, AccessibleName = "Find in report" };
            findStatus = new Label { AutoSize = true, Margin = new Padding(6, 7, 3, 0) };
            findBar.Controls.Add(findQuery);
            AddButton(findBar, "Find", () => FindText(false));
            AddButton(findBar, "Close", CloseFind);
            findBar.Controls.Add(findStatus);
            findQuery.TextChanged += (sender, args) => FindText(true);

            // Buttons and controls
            var buttons = new FlowLayoutPanel {
                Dock = DockStyle.Bottom, AutoSize = true, AutoSizeMode = AutoSizeMode.GrowAndShrink, Padding = new Padding(6)
            };
            if (originalReport != null)
                AddButton(buttons, "Open Spore report", () => OpenPath(originalReport));
            AddButton(buttons, "Copy report", () => Clipboard.SetText(text.Text));
            AddButton(buttons, "Save report", SaveReport);
            AddButton(buttons, "Open crash folder", () => OpenPath(gameFolder));
            // Use the current snapshot's name because live capture reuses the window
            if (saveDump != null)
                AddButton(buttons, "Save minidump", () => saveDump(this.reportName));
            Controls.Add(text);
            Controls.Add(buttons);
            Controls.Add(findBar);
            UpdateReport(report, reportName);
        }

        public void UpdateReport(string report, string name)
        {
            reportName = name;
            text.Text = report;
            text.Select(0, 0);
            text.ScrollToCaret();
            if (findBar.Visible)
                FindText(true);
        }

        protected override bool ProcessCmdKey(ref Message msg, Keys keyData)
        {
            if (keyData == (Keys.Control | Keys.F))
            {
                findBar.Show();
                findQuery.Focus();
                findQuery.SelectAll();
                return true;
            }
            if (keyData == (Keys.Control | Keys.A))
            {
                var target = findQuery.Focused ? findQuery : text;
                target.Focus();
                target.SelectAll();
                return true;
            }
            if (findBar.Visible && keyData == Keys.Escape)
            {
                CloseFind();
                return true;
            }
            if (findBar.Visible && (keyData == Keys.F3 || (findQuery.Focused && keyData == Keys.Enter)))
            {
                FindText(false);
                return true;
            }
            return base.ProcessCmdKey(ref msg, keyData);
        }

        private void FindText(bool fromStart)
        {
            string query = findQuery.Text;
            string report = text.Text;
            if (query.Length == 0)
            {
                findStatus.Text = "";
                text.Select(text.SelectionStart, 0);
                return;
            }

            // A new query starts at the top while Find Next starts after the current selection
            int start = fromStart ? 0 : text.SelectionStart + text.SelectionLength;
            int match = report.IndexOf(query, start, StringComparison.OrdinalIgnoreCase);
            if (match < 0 && start != 0)
                match = report.IndexOf(query, StringComparison.OrdinalIgnoreCase);
            findStatus.Text = match < 0 ? "No matches" : "";
            if (match < 0)
                text.Select(text.SelectionStart, 0);
            else
            {
                text.Select(match, query.Length);
                text.ScrollToCaret();
            }
        }

        private void CloseFind()
        {
            findBar.Hide();
            text.Focus();
        }

        private void SaveReport()
        {
            string report = text.Text;
            string path = ChooseSavePath(this, "Save Spore report", reportName, "txt", "Text report (*.txt)|*.txt");
            if (path != null)
                File.WriteAllText(path, report);
        }

        public void BringToForeground()
        {
            if (WindowState == FormWindowState.Minimized)
                WindowState = FormWindowState.Normal;
            TopMost = true;
            SetForegroundWindow(Handle);
            ReleaseTopMostWhenFocused();
        }

        private void ReleaseTopMostWhenFocused()
        {
            // Keep the popup on top until Windows gives it focus
            if (TopMost)
                BeginInvoke((Action)(() => {
                    if (IsHandleCreated && GetForegroundWindow() == Handle)
                        TopMost = false;
                }));
        }

        protected override void Dispose(bool disposing)
        {
            base.Dispose(disposing);
            if (disposing && reportFont != null)
                reportFont.Dispose();
        }
    }

    private static string ChooseSavePath(IWin32Window owner, string title, string name, string extension, string filter)
    {
        using (var dialog = new SaveFileDialog {
            Title = title, FileName = name + "." + extension, DefaultExt = extension, Filter = filter
        })
            return dialog.ShowDialog(owner) == DialogResult.OK ? dialog.FileName : null;
    }

    private static void OpenPath(string path)
    {
        Process.Start(new ProcessStartInfo(path) { UseShellExecute = true });
    }

    private static Button AddButton(Control parent, string text, Action action)
    {
        var button = new Button { AutoSize = true, Text = text };
        button.Click += (sender, args) => {
            try { action(); }
            catch (Exception) { MessageBox.Show(parent, "Could not " + text.ToLowerInvariant() + ".", "Better Crash Reports"); }
        };
        parent.Controls.Add(button);
        return button;
    }
}
