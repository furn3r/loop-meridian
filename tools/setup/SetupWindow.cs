using System;
using System.ComponentModel;
using System.Diagnostics;
using System.IO;
using System.Reflection;
using System.Runtime.InteropServices;
using System.Threading;
using System.Threading.Tasks;
using System.Windows;
using System.Windows.Automation;
using System.Windows.Controls;
using System.Windows.Interop;
using System.Windows.Markup;
using System.Windows.Media;
using System.Windows.Media.Imaging;
using System.Windows.Shell;
using Forms = System.Windows.Forms;

[assembly: AssemblyTitle("Loop Meridian Setup")]
[assembly: AssemblyProduct("Loop Meridian")]
[assembly: AssemblyCompany("Loop Meridian")]

namespace LoopMeridian.Setup
{
    internal static class Program
    {
        [DllImport("kernel32", CharSet = CharSet.Unicode, SetLastError = true)]
        private static extern bool MoveFileEx(string from, string to, int flags);

        [STAThread]
        private static void Main(string[] args)
        {
            var maintenance = Assembly.GetExecutingAssembly().GetManifestResourceInfo("LoopMeridian.Payload") == null;
            if ((args.Length == 0 && maintenance) || (args.Length != 0 && args[0] == "--uninstall"))
            {
                var scratch = Path.Combine(Path.GetTempPath(), "LoopMeridian-" + Guid.NewGuid().ToString("N") + ".exe");
                File.Copy(Assembly.GetExecutingAssembly().Location, scratch);
                MoveFileEx(scratch, null, 4);
                Process.Start(new ProcessStartInfo(scratch, "--remove " + Process.GetCurrentProcess().Id) {
                    UseShellExecute = false
                });
                return;
            }
            var removal = args.Length == 2 && args[0] == "--remove";
            if (removal)
            {
                try { using (var parent = Process.GetProcessById(Int32.Parse(args[1]))) parent.WaitForExit(5000); }
                catch (ArgumentException) { }
            }
            bool primary;
            using (var mutex = new Mutex(true, @"Global\LoopMeridianSetup", out primary))
            {
                if (!primary)
                {
                    MessageBox.Show("Установщик уже открыт.", "Loop Meridian Setup");
                    return;
                }
                new Application().Run(new SetupWindow(removal));
            }
        }
    }

    internal sealed class SetupWindow : Window
    {
        private static readonly Brush BackgroundInk = BrushOf("#1B1B20");
        private static readonly Brush Panel = BrushOf("#24252A");
        private static readonly Brush Surface = BrushOf("#2B2C32");
        private static readonly Brush Divider = BrushOf("#393B42");
        private static readonly Brush Ink = BrushOf("#F1F2F4");
        private static readonly Brush Secondary = BrushOf("#A9ACB5");
        private static readonly Brush Brand = BrushOf("#0A74E0");
        private static readonly Brush Highlight = BrushOf("#9DCBFF");
        private static readonly Brush Warning = BrushOf("#F2A5A7");

        [DllImport("dwmapi.dll")]
        private static extern int DwmSetWindowAttribute(IntPtr window, int attribute, ref int value, int size);

        private static readonly Style ButtonStyle = (Style)XamlReader.Parse(
            @"<Style xmlns=""http://schemas.microsoft.com/winfx/2006/xaml/presentation""
                xmlns:x=""http://schemas.microsoft.com/winfx/2006/xaml"" TargetType=""Button"">
                <Setter Property=""Template""><Setter.Value><ControlTemplate TargetType=""Button"">
                  <Border x:Name=""shell"" Background=""{TemplateBinding Background}"" BorderBrush=""{TemplateBinding BorderBrush}""
                          BorderThickness=""{TemplateBinding BorderThickness}"" CornerRadius=""7"" Padding=""{TemplateBinding Padding}"">
                    <ContentPresenter VerticalAlignment=""Center"" HorizontalAlignment=""Center"" RecognizesAccessKey=""True""/>
                  </Border>
                  <ControlTemplate.Triggers>
                    <Trigger Property=""IsMouseOver"" Value=""True""><Setter TargetName=""shell"" Property=""Opacity"" Value="".85""/></Trigger>
                    <Trigger Property=""IsPressed"" Value=""True""><Setter TargetName=""shell"" Property=""Opacity"" Value="".72""/></Trigger>
                    <Trigger Property=""IsKeyboardFocused"" Value=""True""><Setter TargetName=""shell"" Property=""BorderBrush"" Value=""#9DCBFF""/></Trigger>
                    <Trigger Property=""IsEnabled"" Value=""False""><Setter TargetName=""shell"" Property=""Opacity"" Value="".48""/></Trigger>
                  </ControlTemplate.Triggers>
                </ControlTemplate></Setter.Value></Setter>
              </Style>");
        private static readonly Style PathStyle = (Style)XamlReader.Parse(
            @"<Style xmlns=""http://schemas.microsoft.com/winfx/2006/xaml/presentation""
                xmlns:x=""http://schemas.microsoft.com/winfx/2006/xaml"" TargetType=""TextBox"">
                <Setter Property=""Template""><Setter.Value><ControlTemplate TargetType=""TextBox"">
                  <Border x:Name=""shell"" Background=""{TemplateBinding Background}"" BorderBrush=""{TemplateBinding BorderBrush}""
                          BorderThickness=""{TemplateBinding BorderThickness}"" CornerRadius=""6"" Padding=""{TemplateBinding Padding}"">
                    <ScrollViewer x:Name=""PART_ContentHost"" VerticalAlignment=""Center""/>
                  </Border>
                  <ControlTemplate.Triggers>
                    <Trigger Property=""IsKeyboardFocused"" Value=""True""><Setter TargetName=""shell"" Property=""BorderBrush"" Value=""#9DCBFF""/></Trigger>
                    <Trigger Property=""IsEnabled"" Value=""False""><Setter TargetName=""shell"" Property=""Opacity"" Value="".55""/></Trigger>
                  </ControlTemplate.Triggers>
                </ControlTemplate></Setter.Value></Setter>
              </Style>");

        private readonly bool removal;
        private readonly TextBlock heading, description, status;
        private readonly StackPanel pathsPanel;
        private readonly Border destinations;
        private readonly Button apply, cancel, close;
        private readonly TextBox appPath, vstPath, samplesPath;
        private readonly ProgressBar progress;
        private bool busy, completed;

        internal SetupWindow(bool removal)
        {
            this.removal = removal;
            Title = "Loop Meridian Setup";
            Width = 664;
            Height = removal ? 320 : 520;
            Background = BackgroundInk;
            Foreground = Ink;
            FontFamily = new FontFamily("Segoe UI");
            FontSize = 13;
            UseLayoutRounding = true;
            WindowStyle = WindowStyle.None;
            ResizeMode = ResizeMode.CanMinimize;
            WindowStartupLocation = WindowStartupLocation.CenterScreen;
            WindowChrome.SetWindowChrome(this, new WindowChrome {
                CaptionHeight = 44, ResizeBorderThickness = new Thickness(0), GlassFrameThickness = new Thickness(0),
                CornerRadius = new CornerRadius(12), UseAeroCaptionButtons = false
            });
            SourceInitialized += delegate { SetDarkFrame(new WindowInteropHelper(this).Handle); };
            Closing += delegate(object sender, CancelEventArgs args) { args.Cancel = busy; };
            var installed = InstallEngine.Read();
            var updating = !removal && installed != null;
            var logo = ReadLogo();
            if (logo != null) Icon = logo;

            var root = new DockPanel { LastChildFill = true };
            Content = new Border {
                Background = BackgroundInk, BorderBrush = Divider, BorderThickness = new Thickness(1),
                CornerRadius = new CornerRadius(12), Child = root
            };
            var title = Text(removal ? "Удаление" : updating ? "Обновление" : "Установка", 13, Secondary, true);
            title.HorizontalAlignment = HorizontalAlignment.Center;
            var caption = new Grid { Height = 44, Background = Brushes.Transparent };
            caption.Children.Add(title);
            var controls = new StackPanel {
                Orientation = Orientation.Horizontal, HorizontalAlignment = HorizontalAlignment.Right,
                VerticalAlignment = VerticalAlignment.Center, Margin = new Thickness(0, 0, 10, 0)
            };
            var minimize = CaptionButton("−", "Свернуть");
            minimize.Click += delegate { SystemCommands.MinimizeWindow(this); };
            controls.Children.Add(minimize);
            close = CaptionButton("×", "Закрыть");
            close.Click += delegate { Close(); };
            controls.Children.Add(close);
            caption.Children.Add(controls);
            var bar = new Border {
                Background = Panel, BorderBrush = Divider, BorderThickness = new Thickness(0, 0, 0, 1),
                CornerRadius = new CornerRadius(11, 11, 0, 0), Child = caption
            };
            DockPanel.SetDock(bar, Dock.Top); root.Children.Add(bar);

            var footer = new Border {
                Background = Panel, BorderBrush = Divider, BorderThickness = new Thickness(0,1,0,0),
                Padding = new Thickness(24,12,24,12), CornerRadius = new CornerRadius(0,0,11,11)
            };
            DockPanel.SetDock(footer, Dock.Bottom); root.Children.Add(footer);
            var buttons = new StackPanel { Orientation = Orientation.Horizontal, HorizontalAlignment = HorizontalAlignment.Right };
            footer.Child = buttons;
            cancel = NewButton("Отмена", false);
            cancel.Margin = new Thickness(0,0,8,0);
            cancel.Click += delegate { Close(); };
            buttons.Children.Add(cancel);
            apply = NewButton(removal ? "Удалить" : updating ? "Обновить" : "Установить", true);
            if (removal) apply.BorderBrush = apply.Background = BrushOf("#A23947");
            apply.IsDefault = true;
            apply.Click += Apply;
            buttons.Children.Add(apply);

            var scroll = new ScrollViewer { VerticalScrollBarVisibility = ScrollBarVisibility.Auto };
            var body = new StackPanel { Margin = new Thickness(24,24,24,16) };
            root.Children.Add(scroll); scroll.Content = body;
            heading = Text("Loop Meridian", 28, Ink, true);
            AutomationProperties.SetAutomationId(heading, "SetupHeading");
            description = Text(removal ? "Приложение и мост будут удалены. Личные сэмплы и проекты FL Studio сохранятся."
                : updating ? "Проверьте папки перед обновлением. Личная библиотека сохранится."
                : "Выберите папки приложения, моста и личной библиотеки.", 13, Secondary);
            description.Margin = new Thickness(0,4,0,0);
            var identity = new DockPanel { Margin = new Thickness(0,0,0,20) };
            if (logo != null)
            {
                var mark = new Image { Source = logo, Width = 56, Height = 56, Margin = new Thickness(0,0,16,0) };
                RenderOptions.SetBitmapScalingMode(mark, BitmapScalingMode.HighQuality);
                DockPanel.SetDock(mark, Dock.Left);
                identity.Children.Add(mark);
            }
            var identityText = new StackPanel { VerticalAlignment = VerticalAlignment.Center };
            identityText.Children.Add(heading);
            identityText.Children.Add(description);
            identity.Children.Add(identityText);
            body.Children.Add(identity);

            pathsPanel = new StackPanel();
            if (!removal)
            {
                var defaults = installed ?? InstallEngine.Defaults();
                appPath = AddPath("Приложение", defaults.AppPath, true);
                vstPath = AddPath("Мост для FL Studio (VST3)", defaults.VstPath, true);
                vstPath.ToolTip = "FL Studio обнаруживает VST3 в стандартных папках.";
                samplesPath = AddPath("Личная библиотека сэмплов", defaults.SamplesPath, false);
            }
            destinations = new Border {
                Background = Panel, BorderBrush = Divider, BorderThickness = new Thickness(1),
                CornerRadius = new CornerRadius(10), Child = pathsPanel,
                Visibility = removal ? Visibility.Collapsed : Visibility.Visible
            };
            body.Children.Add(destinations);
            status = Text("", 13, Secondary);
            status.Margin = new Thickness(0,8,0,0);
            body.Children.Add(status);
            progress = new ProgressBar {
                Height = 4, Background = Divider, Foreground = Highlight, BorderThickness = new Thickness(0),
                Margin = new Thickness(0,8,0,0), Visibility = Visibility.Collapsed
            };
            body.Children.Add(progress);
        }

        private static Brush BrushOf(string value)
        {
            var brush = new SolidColorBrush((Color)ColorConverter.ConvertFromString(value));
            brush.Freeze();
            return brush;
        }

        private static TextBlock Text(string text, double size, Brush brush, bool strong = false)
        {
            return new TextBlock {
                Text = text, FontSize = size, Foreground = brush, TextWrapping = TextWrapping.Wrap,
                FontWeight = strong ? FontWeights.SemiBold : FontWeights.Normal, VerticalAlignment = VerticalAlignment.Center
            };
        }

        private static Button NewButton(string title, bool primary)
        {
            return new Button {
                Content = title, Style = ButtonStyle, Background = primary ? Brand : Surface, Foreground = Ink,
                BorderBrush = primary ? Brand : Divider, BorderThickness = new Thickness(1),
                Padding = new Thickness(14,0,14,0), Height = 35, MinWidth = 94, FontWeight = FontWeights.SemiBold
            };
        }

        private static void SetDarkFrame(IntPtr window)
        {
            var dark = 1;
            if (DwmSetWindowAttribute(window, 20, ref dark, sizeof(int)) != 0)
                DwmSetWindowAttribute(window, 19, ref dark, sizeof(int));
            var rounded = 2;
            DwmSetWindowAttribute(window, 33, ref rounded, sizeof(int));
            var border = 0x423B39;
            DwmSetWindowAttribute(window, 34, ref border, sizeof(int));
        }

        private static ImageSource ReadLogo()
        {
            using (var stream = Assembly.GetExecutingAssembly().GetManifestResourceStream("LoopMeridian.Icon"))
            {
                if (stream == null) return null;
                var image = BitmapFrame.Create(stream, BitmapCreateOptions.PreservePixelFormat, BitmapCacheOption.OnLoad);
                image.Freeze();
                return image;
            }
        }

        private static Button CaptionButton(string glyph, string title)
        {
            var button = new Button {
                Content = glyph, Style = ButtonStyle, Width = 32, Height = 28, Padding = new Thickness(0),
                Background = Brushes.Transparent, Foreground = Secondary, BorderThickness = new Thickness(1),
                FontSize = 16, FontWeight = FontWeights.Normal, ToolTip = title
            };
            button.BorderBrush = Brushes.Transparent;
            button.MouseEnter += delegate { button.Background = Surface; button.Foreground = Ink; };
            button.MouseLeave += delegate { button.Background = Brushes.Transparent; button.Foreground = Secondary; };
            AutomationProperties.SetName(button, title);
            WindowChrome.SetIsHitTestVisibleInChrome(button, true);
            return button;
        }

        private TextBox AddPath(string label, string value, bool separator)
        {
            var block = new StackPanel();
            var labelText = Text(label, 13, Ink, true);
            labelText.Margin = new Thickness(0,0,0,6);
            block.Children.Add(labelText);
            var row = new DockPanel { LastChildFill = true };
            block.Children.Add(row);
            var browse = NewButton("Обзор…", false);
            browse.Margin = new Thickness(8,0,0,0);
            DockPanel.SetDock(browse, Dock.Right);
            row.Children.Add(browse);
            var field = new TextBox {
                Text = value, Style = PathStyle, Background = BackgroundInk, Foreground = Ink, BorderBrush = Divider,
                CaretBrush = Ink, SelectionBrush = Brand, BorderThickness = new Thickness(1),
                Padding = new Thickness(10,0,10,0), Height = 35,
                VerticalContentAlignment = VerticalAlignment.Center
            };
            AutomationProperties.SetLabeledBy(field, labelText);
            row.Children.Add(field);
            browse.Click += delegate {
                using (var chooser = new Forms.FolderBrowserDialog { Description = label, ShowNewFolderButton = true })
                {
                    if (Directory.Exists(field.Text)) chooser.SelectedPath = field.Text;
                    if (chooser.ShowDialog(new PickerOwner(new WindowInteropHelper(this).Handle)) == Forms.DialogResult.OK)
                        field.Text = chooser.SelectedPath;
                }
            };
            pathsPanel.Children.Add(new Border {
                Padding = new Thickness(16,12,16,12), BorderBrush = Divider,
                BorderThickness = new Thickness(0,0,0,separator ? 1 : 0), Child = block
            });
            return field;
        }

        private async void Apply(object sender, RoutedEventArgs args)
        {
            if (completed) { Close(); return; }
            busy = true;
            pathsPanel.IsEnabled = false;
            apply.IsEnabled = cancel.IsEnabled = close.IsEnabled = false;
            status.Foreground = Secondary;
            status.Text = removal ? "Подготовка к удалению…" : "Подготовка к установке…";
            progress.Visibility = Visibility.Visible;
            progress.IsIndeterminate = true;
            var updates = new Progress<string>(message => { if (busy) status.Text = message; });
            try
            {
                if (removal) await Task.Run(() => InstallEngine.Uninstall(updates));
                else
                {
                    var paths = new InstallPaths {
                        AppPath = appPath.Text, VstPath = vstPath.Text, SamplesPath = samplesPath.Text,
                        Version = Assembly.GetExecutingAssembly().GetName().Version.ToString(3)
                    };
                    await Task.Run(() => InstallEngine.Install(paths, updates));
                    appPath.Text = paths.AppPath; vstPath.Text = paths.VstPath; samplesPath.Text = paths.SamplesPath;
                }
                completed = true;
                heading.Text = removal ? "Loop Meridian удалён" : "Loop Meridian установлен";
                description.Text = removal ? "Личная библиотека осталась в выбранной папке." :
                    "Приложение доступно на рабочем столе и в меню «Пуск». В FL Studio просканируйте VST3 и добавьте Loop Meridian Bridge в Mixer.";
                status.Text = removal ? "" : "Папка сэмплов подключена к Loop Meridian.";
                if (!removal && !InstallEngine.IsStandardVstFolder(vstPath.Text))
                    status.Text += " Для обнаружения моста в FL Studio переустановите его в стандартную папку VST3.";
                destinations.Visibility = Visibility.Collapsed;
                cancel.Visibility = Visibility.Collapsed;
                apply.Content = "Готово";
            }
            catch (Exception error)
            {
                status.Foreground = Warning;
                status.Text = error is UnauthorizedAccessException ? "Windows запретила запись в одну из выбранных папок." : error.Message;
                pathsPanel.IsEnabled = true;
            }
            finally
            {
                busy = false;
                progress.IsIndeterminate = false;
                progress.Visibility = Visibility.Collapsed;
                apply.IsEnabled = cancel.IsEnabled = close.IsEnabled = true;
            }
        }

        private sealed class PickerOwner : Forms.IWin32Window
        {
            public IntPtr Handle { get; private set; }
            public PickerOwner(IntPtr handle) { Handle = handle; }
        }
    }
}
