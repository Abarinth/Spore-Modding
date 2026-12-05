using System;
using System.ComponentModel;
using System.Diagnostics;
using System.Drawing;
using System.IO;
using System.Runtime.InteropServices;
using System.Text;
using System.Threading.Tasks;
using System.Windows.Forms;
using Microsoft.Win32.SafeHandles;

internal static partial class Reporter
{
    private sealed class LiveMonitor : ApplicationContext
    {
        // WAIT_TIMEOUT means the process is still running
        private const uint WaitTimeout = 258;

        // Keybindings for the live snapshot (ctrl + shift + F10)
        private const int HotkeyId = 1;
        // MOD_NOREPEAT prevents a held shortcut from triggering repeated captures
        private const uint HotkeyModifiers = 0x4000 | 0x0002 | 0x0004;

        private const int PollIntervalMs = 500;

        private const int WaitChainTimeoutMs = 3000;

        // Wait chain info for Spore's window thread
        // https://learn.microsoft.com/en-us/windows/win32/debug/wait-chain-traversal
        private const int WaitNodeSize = 280; // bytes per WAITCHAIN_NODE_INFO record
        private const int MaximumWaitNodes = 16; // WCT_MAX_NODE_COUNT, max number of nodes to be requested

        private readonly IntPtr game;
        private readonly uint gameId;
        private readonly string folder;
        private readonly SharedJournal journal; // Where it fetches log data
        private readonly NotifyIcon tray;
        private readonly ContextMenuStrip menu;
        private readonly HotkeyWindow hotkey;
        private readonly Timer timer;

        private ReportWindow reportWindow;
        private IntPtr gameWindow;

        // Stopwatch timestamp of the first hung check, or 0 if we haven't seen a hang
        private long firstHungSample;
        private bool capturing;
        private bool disposed;
        private Task<string> waitChain;

        public LiveMonitor(IntPtr game, string folder, SharedJournal journal)
        {
            this.game = game;
            this.folder = folder;
            this.journal = journal;
            gameId = GetProcessId(game);
            if (gameId == 0)
                throw new Win32Exception(Marshal.GetLastWin32Error());

            // Tray icon to open the live reporter in case the keybind doesn't work
            hotkey = new HotkeyWindow(Capture);
            menu = new ContextMenuStrip();
            menu.Items.Add(hotkey.Registered ? "Capture Spore report (Ctrl+Shift+F10)" : "Capture Spore report",
                null, (sender, args) => Capture());
            tray = new NotifyIcon {
                Icon = SystemIcons.Application,
                Text = "Better Crash Reports",
                ContextMenuStrip = menu,
                Visible = true
            };
            tray.DoubleClick += (sender, args) => Capture();

            timer = new Timer { Interval = PollIntervalMs };
            timer.Tick += (sender, args) => Poll();
            timer.Start();
        }

        private void Poll()
        {
            if (WaitForSingleObject(game, 0) != WaitTimeout)
            {
                // Hand back to Watch for the final journal read
                timer.Stop();
                ExitThread();
                return;
            }

            // Spore can recreate its window, so reusing a stale handle can make us miss a hang
            uint owner;
            if (gameWindow == IntPtr.Zero || GetWindowThreadProcessId(gameWindow, out owner) == 0 || owner != gameId)
            {
                try
                {
                    using (var process = Process.GetProcessById((int)gameId))
                        gameWindow = process.MainWindowHandle;
                }
                catch (ArgumentException) { gameWindow = IntPtr.Zero; }
                catch (InvalidOperationException) { gameWindow = IntPtr.Zero; }
                firstHungSample = 0;
            }

            if (gameWindow == IntPtr.Zero || !IsHungAppWindow(gameWindow))
            {
                firstHungSample = 0;
                return;
            }

            // Measure from the first poll that sees the hang
            if (firstHungSample == 0)
                firstHungSample = Stopwatch.GetTimestamp();
        }

        private async void Capture()
        {
            // Ignore repeat capture requests while Windows is busy
            if (capturing || WaitForSingleObject(game, 0) != WaitTimeout)
                return;

            capturing = true;
            try
            {
                uint owner;
                uint thread = GetWindowThreadProcessId(gameWindow, out owner);
                if (owner != gameId)
                    thread = 0;

                string windowState = thread == 0 ? "Game window unavailable" :
                    firstHungSample == 0 ? "Responsive at the most recent check" :
                    "Windows marked the game window unresponsive for at least " +
                    (long)((Stopwatch.GetTimestamp() - firstHungSample) / (double)Stopwatch.Frequency) + " seconds";

                // Grab the journal now because Spore can keep logging during the wait chain query
                var report = new StringBuilder("Better Crash Reports - Live Capture").AppendLine();
                var captured = DateTime.Now;
                report.AppendLine("Captured: " + captured.ToString("yyyy-MM-dd HH:mm:ss"));
                report.AppendLine("Game window: " + windowState);
                AppendJournal(report, journal.Read());

                // The timeout bounds how long the UI waits and the worker can still be running
                if (waitChain == null || waitChain.IsCompleted)
                {
                    Task<string> query = Task.Run(() => DescribeWaitChain(thread));
                    waitChain = query;
                    report.AppendLine().AppendLine(await Task.WhenAny(query, Task.Delay(WaitChainTimeoutMs)) == query
                        ? await query : "Windows did not return a wait chain within three seconds.");
                }
                else
                    report.AppendLine().AppendLine("A previous Windows wait-chain query is still running.");

                // If Spore exits during the query, let Watch handle the exit report
                if (disposed || WaitForSingleObject(game, 0) != WaitTimeout)
                    return;

                string name = "Spore-live-" + captured.ToString("yyyyMMdd-HHmmss");
                string text = UserPath.Replace(report.ToString(), "$1<redacted>");

                if (reportWindow == null)
                {
                    reportWindow = new ReportWindow(text, folder, name, true, SaveDump);
                    reportWindow.FormClosed += (sender, args) => { reportWindow = null; };
                    reportWindow.Show();
                }
                else
                {
                    reportWindow.UpdateReport(text, name);
                    reportWindow.BringToForeground();
                }
            }
            catch (Exception)
            {
                MessageBox.Show("Could not capture a live Spore report.", "Better Crash Reports");
            }
            finally { capturing = false; }
        }

        private void SaveDump(string name)
        {
            if (WaitForSingleObject(game, 0) != WaitTimeout)
                throw new InvalidOperationException("Spore has exited.");
            string path = ChooseSavePath(reportWindow, "Save minidump (may contain Spore memory)", name, "mdmp",
                "Minidump (*.mdmp)|*.mdmp");
            // Spore can exit while the save dialog is up
            if (path == null || disposed || WaitForSingleObject(game, 0) != WaitTimeout)
                return;

            // DbgHelp needs query and VM read access because the watcher handle can't read game memory
            IntPtr handle = OpenProcess(0x0410, false, gameId); // PROCESS_QUERY_INFORMATION and PROCESS_VM_READ
            if (handle == IntPtr.Zero)
                throw new Win32Exception(Marshal.GetLastWin32Error());

            // Keep the old dump until the new one is complete
            string temporary = Path.Combine(Path.GetDirectoryName(path), Guid.NewGuid().ToString("N") + ".tmp");
            try
            {
                using (var file = new FileStream(temporary, FileMode.CreateNew, FileAccess.Write))
                {
                    // MiniDumpNormal (0) captures the data needed for thread stack traces
                    if (!MiniDumpWriteDump(handle, gameId, file.SafeFileHandle, 0,
                        IntPtr.Zero, IntPtr.Zero, IntPtr.Zero))
                        throw new Win32Exception(Marshal.GetLastWin32Error());
                }
                if (File.Exists(path))
                    File.Replace(temporary, path, null);
                else
                    File.Move(temporary, path);
            }
            finally
            {
                CloseHandle(handle);
                File.Delete(temporary);
            }
            MessageBox.Show(reportWindow, "Minidump saved.", "Better Crash Reports");
        }

        protected override void Dispose(bool disposing)
        {
            if (disposing && !disposed)
            {
                disposed = true;
                timer.Dispose();
                tray.Dispose();
                menu.Dispose();
                hotkey.Dispose();
                if (reportWindow != null)
                    reportWindow.Dispose();
            }
            base.Dispose(disposing);
        }

        private static string DescribeWaitChain(uint thread)
        {
            const uint threadNode = 8; // WctThreadType in the Windows SDK
            const int objectStatusOffset = 4; // After ObjectType
            const int threadIdOffset = 12; // After ObjectType, ObjectStatus and the ProcessId in ThreadObject
            if (thread == 0)
                return "Window-thread wait chain unavailable.";

            var session = OpenThreadWaitChainSession(0, IntPtr.Zero);
            if (session == IntPtr.Zero)
                return "Windows could not open a wait-chain session.";
            var nodes = new byte[MaximumWaitNodes * WaitNodeSize];
            int count = MaximumWaitNodes;
            bool cycle;
            try
            {
                // Follow waits and critical sections across processes (both WCT_OUT_OF_PROC flags)
                if (!GetThreadWaitChain(session, IntPtr.Zero, 0x5, thread, ref count, nodes, out cycle))
                    return "Windows could not read the window-thread wait chain.";

                // Leave lock names out of the report
                var chain = new StringBuilder(cycle ? "Window-thread wait chain (cycle reported)" : "Window-thread wait chain");
                string[] names = { "Unknown", "Critical section", "SendMessage", "Mutex", "ALPC", "COM",
                    "Thread wait", "Process wait", "Thread", "COM activation", "Unknown", "Socket I/O", "SMB I/O" };
                string[] states = { "unknown", "access denied", "running", "blocked", "PID only", "RPCSS",
                    "owned", "unowned", "abandoned", "unknown", "error" };
                for (int i = 0; i < Math.Min(count, MaximumWaitNodes); ++i)
                {
                    // Use the Windows record stride and read thread IDs only from thread nodes
                    int offset = i * WaitNodeSize;
                    uint type = BitConverter.ToUInt32(nodes, offset);
                    uint state = BitConverter.ToUInt32(nodes, offset + objectStatusOffset);
                    chain.AppendLine().Append("  ").Append(type < names.Length ? names[type] : names[0]);
                    if (type == threadNode)
                        chain.Append(" ").Append(BitConverter.ToUInt32(nodes, offset + threadIdOffset));
                    chain.Append(" (").Append(state < states.Length ? states[state] : states[0]).Append(")");
                }
                return chain.ToString();
            }
            finally { CloseThreadWaitChainSession(session); }
        }

        private sealed class HotkeyWindow : NativeWindow, IDisposable
        {
            private readonly Action capture;
            public readonly bool Registered;

            public HotkeyWindow(Action capture)
            {
                this.capture = capture;
                // Use a window that only receives messages so the hotkey works without an open report
                CreateHandle(new CreateParams { Parent = new IntPtr(-3) });
                Registered = RegisterHotKey(Handle, HotkeyId, HotkeyModifiers, (uint)Keys.F10);
            }

            protected override void WndProc(ref Message message)
            {
                if (message.Msg == 0x0312 && message.WParam.ToInt32() == HotkeyId)
                    capture();
                base.WndProc(ref message);
            }

            public void Dispose()
            {
                if (Registered)
                    UnregisterHotKey(Handle, HotkeyId);
                DestroyHandle();
            }
        }

        [DllImport("kernel32.dll", SetLastError = true)]
        private static extern uint GetProcessId(IntPtr process);
        [DllImport("kernel32.dll", SetLastError = true)]
        private static extern IntPtr OpenProcess(uint access, bool inherit, uint processId);
        [DllImport("user32.dll")]
        private static extern bool IsHungAppWindow(IntPtr window);
        [DllImport("user32.dll")]
        private static extern uint GetWindowThreadProcessId(IntPtr window, out uint processId);
        [DllImport("user32.dll")]
        private static extern bool RegisterHotKey(IntPtr window, int id, uint modifiers, uint key);
        [DllImport("user32.dll")]
        private static extern bool UnregisterHotKey(IntPtr window, int id);
        [DllImport("advapi32.dll")]
        private static extern IntPtr OpenThreadWaitChainSession(uint flags, IntPtr callback);
        [DllImport("advapi32.dll")]
        private static extern void CloseThreadWaitChainSession(IntPtr session);
        [DllImport("advapi32.dll")]
        private static extern bool GetThreadWaitChain(IntPtr session, IntPtr context, uint flags, uint thread,
            ref int count, [Out] byte[] nodes, out bool cycle);
        [DllImport("dbghelp.dll", SetLastError = true)]
        private static extern bool MiniDumpWriteDump(IntPtr process, uint processId, SafeFileHandle file,
            uint type, IntPtr exception, IntPtr streams, IntPtr callbacks);
    }
}
