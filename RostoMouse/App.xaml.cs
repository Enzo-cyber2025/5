using System.IO;
using System.Windows;
using System.Windows.Threading;

namespace RostoMouse;

public partial class App : Application
{
    private static readonly string StartupLogPath = Path.Combine(
        Environment.GetFolderPath(Environment.SpecialFolder.LocalApplicationData),
        "RostoMouse", "startup-error.log");

    public App()
    {
        DispatcherUnhandledException += App_DispatcherUnhandledException;
        AppDomain.CurrentDomain.UnhandledException += (_, args) =>
        {
            if (args.ExceptionObject is Exception exception) WriteStartupError(exception);
        };
    }

    private void App_DispatcherUnhandledException(object sender, DispatcherUnhandledExceptionEventArgs e)
    {
        WriteStartupError(e.Exception);
        MessageBox.Show(
            $"O RostoMouse encontrou um erro e não conseguiu abrir.\n\n{e.Exception.GetBaseException().Message}\n\nDetalhes: {StartupLogPath}",
            "Falha ao iniciar o RostoMouse", MessageBoxButton.OK, MessageBoxImage.Error);
        e.Handled = true;
        Shutdown(-1);
    }

    private static void WriteStartupError(Exception exception)
    {
        try
        {
            Directory.CreateDirectory(Path.GetDirectoryName(StartupLogPath)!);
            File.AppendAllText(StartupLogPath,
                $"[{DateTime.Now:O}] {exception}\r\n\r\n");
        }
        catch { }
    }
}
