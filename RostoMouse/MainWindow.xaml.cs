using System.Globalization;
using System.IO;
using System.Net.Http;
using System.Runtime.InteropServices;
using System.Text.Json;
using System.Windows;
using System.Windows.Controls;
using System.Windows.Interop;
using System.Windows.Input;
using System.Windows.Media;
using Microsoft.ML.OnnxRuntime;
using Microsoft.ML.OnnxRuntime.Tensors;
using OpenCvSharp;

namespace RostoMouse;

public partial class MainWindow : System.Windows.Window
{
    private const int HotkeyId = 0x524D;
    private const int ModNoRepeat = 0x4000;
    private const int NetworkSize = 640;
    private const float FaceThreshold = .50f;
    private static readonly int[] Strides = [8, 16, 32];
    private static readonly int[][] MinSizes = [[16, 32], [64, 128], [256, 512]];
    private static readonly HttpClient Http = new() { Timeout = TimeSpan.FromMinutes(3) };
    private readonly string _settingsPath = Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.LocalApplicationData), "RostoMouse", "settings.json");
    private readonly string _modelCachePath = Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.LocalApplicationData), "RostoMouse", "models", "retinaface.onnx");
    private readonly JsonSerializerOptions _jsonOptions = new() { WriteIndented = true };
    private HwndSource? _source;
    private InferenceSession? _session;
    private CancellationTokenSource? _cameraCancellation;
    private Task? _cameraTask;
    private bool _hotkeyRegistered;
    private volatile bool _isConnected;
    private volatile bool _isTracking;
    private bool _waitingForKey;
    private int _hotkey = 0x77; // F8
    private int _targetFps = 120;
    private double _measuredCameraFps;
    private bool _hasFace;
    private bool _hasCalibration;
    private bool _invertX, _invertY;
    private bool _isCalibrating;
    private readonly List<double> _calibrationXs = [];
    private readonly List<double> _calibrationYs = [];
    private DateTime _calibrationStartedAt;
    private const int CalibrationSampleTarget = 40;
    private double _faceX = .5, _faceY = .5;
    private double _centerX = .5, _centerY = .5;
    private double _smoothedX = .5, _smoothedY = .5;
    private double _sensitivity = 1.0, _smooth = .35;

    public MainWindow()
    {
        InitializeComponent();
        LoadSettings();
        SourceInitialized += Window_SourceInitialized;
        PreviewKeyDown += MainWindow_PreviewKeyDown;
        RadarCanvas.SizeChanged += RadarCanvas_SizeChanged;
        UpdateHotkeyLabels();
        UpdateRadarSize();
    }

    private void Window_SourceInitialized(object? sender, EventArgs e)
    {
        _source = HwndSource.FromHwnd(new WindowInteropHelper(this).Handle);
        _source.AddHook(WindowHook);
        RegisterHotkey();
    }

    private IntPtr WindowHook(IntPtr hwnd, int msg, IntPtr wParam, IntPtr lParam, ref bool handled)
    {
        if (msg == 0x0312 && wParam.ToInt32() == HotkeyId)
        {
            if (_isConnected) SetTracking(!_isTracking);
            handled = true;
        }
        return IntPtr.Zero;
    }

    private async void CameraButton_Click(object sender, RoutedEventArgs e)
    {
        if (_isConnected)
        {
            await DisconnectCameraAsync();
            return;
        }

        CameraButton.IsEnabled = false;
        CameraButton.Content = "Preparando IA CUDA…";
        SetStatus("Carregando rastreador neural…", "#F2C879");
        try
        {
            await EnsureModelAsync();
            await Task.Run(InitializeCudaSession);

            _cameraCancellation = new CancellationTokenSource();
            var started = new TaskCompletionSource<bool>(TaskCreationOptions.RunContinuationsAsynchronously);
            _cameraTask = Task.Run(() => CameraLoop(_cameraCancellation.Token, started));
            if (!await started.Task.WaitAsync(TimeSpan.FromSeconds(20)))
                throw new InvalidOperationException("Não foi possível abrir a webcam. Verifique se outro aplicativo está usando-a.");

            _isConnected = true;
            CameraButton.Content = "Desconectar câmera";
            CameraButton.IsEnabled = true;
            ToggleButton.IsEnabled = true;
            CalibrateButton.IsEnabled = true;
            TargetFpsSlider.IsEnabled = false;
            RadarHint.Visibility = Visibility.Collapsed;
            SetStatus("Webcam pronta · IA em CUDA", "#58E0C1");
            SaveSettings();
        }
        catch (Exception ex)
        {
            await StopCameraWorkerAsync();
            _session?.Dispose();
            _session = null;
            CameraButton.Content = "Conectar câmera";
            CameraButton.IsEnabled = true;
            TargetFpsSlider.IsEnabled = true;
            SetStatus("Desconectado", "#78849D");
            MessageBox.Show(this, ExplainStartupError(ex), "Não foi possível iniciar o RostoMouse", MessageBoxButton.OK, MessageBoxImage.Warning);
        }
    }

    private async Task EnsureModelAsync()
    {
        var packaged = Path.Combine(AppContext.BaseDirectory, "models", "retinaface.onnx");
        if (File.Exists(packaged) && new FileInfo(packaged).Length > 10_000_000) return;
        if (File.Exists(_modelCachePath) && new FileInfo(_modelCachePath).Length > 10_000_000) return;

        SetStatus("Baixando modelo de visão neural (≈52 MB)…", "#F2C879");
        Directory.CreateDirectory(Path.GetDirectoryName(_modelCachePath)!);
        var temporary = _modelCachePath + ".download";
        try
        {
            using var response = await Http.GetAsync("https://github.com/leandroveronezi/go-onnxface/releases/download/models-v1/retinaface.onnx", HttpCompletionOption.ResponseHeadersRead);
            response.EnsureSuccessStatusCode();
            await using var source = await response.Content.ReadAsStreamAsync();
            await using var destination = new FileStream(temporary, FileMode.Create, FileAccess.Write, FileShare.None, 1024 * 128, useAsync: true);
            await source.CopyToAsync(destination);
            await destination.FlushAsync();
            if (destination.Length < 10_000_000) throw new InvalidDataException("O arquivo do modelo baixado está incompleto.");
            File.Move(temporary, _modelCachePath, overwrite: true);
        }
        finally
        {
            if (File.Exists(temporary)) File.Delete(temporary);
        }
    }

    private void InitializeCudaSession()
    {
        AddCudaRuntimeSearchPath();
        var packaged = Path.Combine(AppContext.BaseDirectory, "models", "retinaface.onnx");
        var model = File.Exists(packaged) ? packaged : _modelCachePath;
        var options = new SessionOptions { GraphOptimizationLevel = GraphOptimizationLevel.ORT_ENABLE_ALL };
        try
        {
            options.AppendExecutionProvider_CUDA(0);
            _session = new InferenceSession(model, options);
        }
        finally { options.Dispose(); }

        var input = _session.InputMetadata.Keys.FirstOrDefault();
        if (input != "input0" || !_session.OutputMetadata.ContainsKey("loc") || !_session.OutputMetadata.ContainsKey("conf"))
        {
            _session.Dispose();
            _session = null;
            throw new InvalidDataException("O modelo de detecção baixado não tem os tensores esperados.");
        }
    }

    private void CameraLoop(CancellationToken token, TaskCompletionSource<bool> started)
    {
        try
        {
            using var capture = new VideoCapture();
            if (!capture.Open(0, VideoCaptureAPIs.DSHOW) && !capture.Open(0, VideoCaptureAPIs.MSMF))
            {
                started.TrySetResult(false);
                return;
            }
            capture.Set(VideoCaptureProperties.FrameWidth, 640);
            capture.Set(VideoCaptureProperties.FrameHeight, 480);
            var requestedFps = Volatile.Read(ref _targetFps);
            capture.Set(VideoCaptureProperties.Fps, requestedFps);
            using var frame = new Mat();
            using var resized = new Mat();
            var tensorValues = new float[3 * NetworkSize * NetworkSize];

            // Measure actual frames delivered by the camera before neural inference begins.
            var cameraProbe = System.Diagnostics.Stopwatch.StartNew();
            var cameraProbeFrames = 0;
            while (!token.IsCancellationRequested && cameraProbe.Elapsed < TimeSpan.FromSeconds(1))
            {
                if (capture.Read(frame) && !frame.Empty()) cameraProbeFrames++;
            }
            _measuredCameraFps = cameraProbeFrames / Math.Max(.001, cameraProbe.Elapsed.TotalSeconds);
            var driverFps = capture.Get(VideoCaptureProperties.Fps);
            Dispatcher.BeginInvoke(() => ReportCameraFps(_measuredCameraFps, driverFps, requestedFps));
            started.TrySetResult(true);

            var timer = System.Diagnostics.Stopwatch.StartNew();
            var lastDetection = 0L;
            var inferenceWindowStart = timer.ElapsedTicks;
            var inferenceCount = 0;
            while (!token.IsCancellationRequested)
            {
                if (!capture.Read(frame) || frame.Empty())
                {
                    Thread.Sleep(12);
                    continue;
                }
                var targetFps = Math.Clamp(Volatile.Read(ref _targetFps), 15, 120);
                var now = timer.ElapsedTicks;
                var frameInterval = System.Diagnostics.Stopwatch.Frequency / (double)targetFps;
                if (now - lastDetection < frameInterval) continue;
                lastDetection = now;

                var hit = DetectFace(frame, resized, tensorValues);
                inferenceCount++;
                if (hit is null)
                    Dispatcher.BeginInvoke(() => MarkFaceLost());
                else
                    Dispatcher.BeginInvoke(() => UpdateFace(hit.Value.X, hit.Value.Y, hit.Value.Score));

                var elapsedTicks = now - inferenceWindowStart;
                if (elapsedTicks >= System.Diagnostics.Stopwatch.Frequency)
                {
                    var measuredInferenceFps = inferenceCount * (double)System.Diagnostics.Stopwatch.Frequency / elapsedTicks;
                    Dispatcher.BeginInvoke(() => ReportInferenceFps(measuredInferenceFps));
                    inferenceCount = 0;
                    inferenceWindowStart = now;
                }
            }
        }
        catch (Exception ex)
        {
            started.TrySetException(ex);
            if (!token.IsCancellationRequested)
                Dispatcher.BeginInvoke(() => CameraLoopFailed(ex));
        }
    }

    private FaceHit? DetectFace(Mat frame, Mat resized, float[] values)
    {
        var width = frame.Cols;
        var height = frame.Rows;
        if (width < 1 || height < 1 || _session is null) return null;
        var scale = Math.Min((double)NetworkSize / width, (double)NetworkSize / height);
        var newWidth = Math.Max(1, (int)Math.Round(width * scale));
        var newHeight = Math.Max(1, (int)Math.Round(height * scale));
        Cv2.Resize(frame, resized, new OpenCvSharp.Size(newWidth, newHeight), 0, 0, InterpolationFlags.Linear);
        Array.Clear(values);

        const int plane = NetworkSize * NetworkSize;
        for (var y = 0; y < newHeight; y++)
        for (var x = 0; x < newWidth; x++)
        {
            var pixel = resized.At<Vec3b>(y, x); // OpenCV BGR
            var i = y * NetworkSize + x;
            values[i] = pixel.Item0 - 104;            // B
            values[plane + i] = pixel.Item1 - 117;   // G
            values[2 * plane + i] = pixel.Item2 - 123; // R
        }

        var tensor = new DenseTensor<float>(values, [1, 3, NetworkSize, NetworkSize]);
        var input = NamedOnnxValue.CreateFromTensor("input0", tensor);
        using var outputs = _session.Run([input]);
        var loc = outputs.First(x => x.Name == "loc").AsTensor<float>();
        var conf = outputs.First(x => x.Name == "conf").AsTensor<float>();
        var candidates = new List<Detection>(128);
        var index = 0;
        const double variance0 = .1, variance1 = .2;

        for (var level = 0; level < Strides.Length; level++)
        {
            var stride = Strides[level];
            var grid = (int)Math.Ceiling((double)NetworkSize / stride);
            for (var row = 0; row < grid; row++)
            for (var col = 0; col < grid; col++)
            foreach (var minSize in MinSizes[level])
            {
                var score = conf[0, index, 1];
                if (score > FaceThreshold)
                {
                    var cx = (col + .5) * stride / NetworkSize;
                    var cy = (row + .5) * stride / NetworkSize;
                    var size = (double)minSize / NetworkSize;
                    var boxCx = cx + loc[0, index, 0] * variance0 * size;
                    var boxCy = cy + loc[0, index, 1] * variance0 * size;
                    var boxW = size * Math.Exp(loc[0, index, 2] * variance1);
                    var boxH = size * Math.Exp(loc[0, index, 3] * variance1);
                    var x1 = (boxCx - boxW / 2) * NetworkSize;
                    var y1 = (boxCy - boxH / 2) * NetworkSize;
                    var x2 = (boxCx + boxW / 2) * NetworkSize;
                    var y2 = (boxCy + boxH / 2) * NetworkSize;
                    // Undo the top-left letterbox resize and clamp to the captured image bounds.
                    x1 = Math.Clamp(x1 / scale, 0, width);
                    x2 = Math.Clamp(x2 / scale, 0, width);
                    y1 = Math.Clamp(y1 / scale, 0, height);
                    y2 = Math.Clamp(y2 / scale, 0, height);
                    if (x2 > x1 && y2 > y1)
                        candidates.Add(new Detection(x1, y1, x2, y2, score));
                }
                index++;
            }
        }

        var best = NonMaximumSuppression(candidates)
            .OrderByDescending(f => (f.X2 - f.X1) * (f.Y2 - f.Y1))
            .FirstOrDefault();
        return best is null ? null : new FaceHit((best.X1 + best.X2) / (2 * width), (best.Y1 + best.Y2) / (2 * height), best.Score);
    }

    private static List<Detection> NonMaximumSuppression(List<Detection> candidates)
    {
        var ordered = candidates.OrderByDescending(x => x.Score).ToList();
        var kept = new List<Detection>();
        foreach (var candidate in ordered)
        {
            var suppress = false;
            foreach (var accepted in kept)
            {
                var left = Math.Max(candidate.X1, accepted.X1);
                var top = Math.Max(candidate.Y1, accepted.Y1);
                var right = Math.Min(candidate.X2, accepted.X2);
                var bottom = Math.Min(candidate.Y2, accepted.Y2);
                var intersection = Math.Max(0, right - left + 1) * Math.Max(0, bottom - top + 1);
                var areaA = (candidate.X2 - candidate.X1 + 1) * (candidate.Y2 - candidate.Y1 + 1);
                var areaB = (accepted.X2 - accepted.X1 + 1) * (accepted.Y2 - accepted.Y1 + 1);
                if (intersection / Math.Max(1, areaA + areaB - intersection) > .4)
                {
                    suppress = true;
                    break;
                }
            }
            if (!suppress) kept.Add(candidate);
        }
        return kept;
    }

    private void UpdateFace(double x, double y, float confidence)
    {
        _faceX = Math.Clamp(x, 0, 1);
        _faceY = Math.Clamp(y, 0, 1);
        _hasFace = true;
        FaceBadge.Text = "IA · ROSTO DETECTADO";
        FaceBadge.Foreground = (Brush)FindResource("AccentBrush");
        PositionText.Text = $"Rosto: {_faceX:P0} horizontal · {_faceY:P0} vertical · {confidence:P0} confiança";
        UpdateRadar();
        if (_isCalibrating)
        {
            _calibrationXs.Add(_faceX);
            _calibrationYs.Add(_faceY);
            PositionText.Text = $"Amostras da calibração: {_calibrationXs.Count}/{CalibrationSampleTarget} · mantenha a cabeça imóvel";
            if (_calibrationXs.Count >= CalibrationSampleTarget)
                CompleteCalibration();
            else if (DateTime.UtcNow - _calibrationStartedAt > TimeSpan.FromSeconds(6))
            {
                if (_calibrationXs.Count >= 15) CompleteCalibration();
                else CancelCalibration("Rosto perdido durante a calibração. Tente novamente.");
            }
        }
        if (_isTracking) MoveMouse(_faceX, _faceY);
    }

    private void MarkFaceLost()
    {
        if (_isCalibrating && DateTime.UtcNow - _calibrationStartedAt > TimeSpan.FromSeconds(6))
        {
            if (_calibrationXs.Count >= 15) CompleteCalibration();
            else CancelCalibration("Rosto perdido durante a calibração. Tente novamente.");
        }
        if (!_hasFace) return;
        _hasFace = false;
        FaceBadge.Text = "PROCURANDO ROSTO";
        FaceBadge.Foreground = (Brush)FindResource("MutedBrush");
        PositionText.Text = "Posição: rosto não detectado";
        UpdateRadar();
    }

    private void CameraLoopFailed(Exception exception)
    {
        if (!_isConnected) return;
        if (_isCalibrating) CancelCalibration("Calibração interrompida.");
        SetTracking(false);
        _isConnected = false;
        CameraButton.Content = "Conectar câmera";
        ToggleButton.IsEnabled = false;
        CalibrateButton.IsEnabled = false;
        TargetFpsSlider.IsEnabled = true;
        SetStatus("Falha na captura da webcam", "#F2C879");
        MessageBox.Show(this, exception.Message, "A captura da webcam foi interrompida", MessageBoxButton.OK, MessageBoxImage.Warning);
    }

    private void MoveMouse(double x, double y)
    {
        var deltaX = (x - _centerX) * (_invertX ? -1 : 1);
        var deltaY = (y - _centerY) * (_invertY ? -1 : 1);
        const double deadZone = .012;
        if (Math.Abs(deltaX) < deadZone) deltaX = 0;
        if (Math.Abs(deltaY) < deadZone) deltaY = 0;
        var range = .22 / _sensitivity;
        var ratioX = Math.Clamp(deltaX / range, -1, 1);
        var ratioY = Math.Clamp(deltaY / range, -1, 1);
        var targetX = VirtualScreenLeft + (ratioX + 1) * .5 * (VirtualScreenWidth - 1);
        var targetY = VirtualScreenTop + (ratioY + 1) * .5 * (VirtualScreenHeight - 1);
        _smoothedX += (targetX - _smoothedX) * _smooth;
        _smoothedY += (targetY - _smoothedY) * _smooth;
        SetCursorPos((int)Math.Round(_smoothedX), (int)Math.Round(_smoothedY));
    }

    private void SetTracking(bool enabled)
    {
        _isTracking = enabled && _isConnected;
        ModeText.Text = _isTracking ? "MOUSE ATIVO · CUDA" : "PAUSADO";
        ModeText.Foreground = _isTracking ? (Brush)FindResource("AccentBrush") : (Brush)new BrushConverter().ConvertFromString("#AEB9CF")!;
        ToggleButton.Content = _isTracking ? $"Pausar mouse  ·  {GetKeyName(_hotkey)}" : $"Ativar mouse  ·  {GetKeyName(_hotkey)}";
        ToggleButton.Style = (Style)FindResource(_isTracking ? "SecondaryButton" : "PrimaryButton");
        if (_isTracking)
        {
            _smoothedX = CursorPositionX;
            _smoothedY = CursorPositionY;
            SetStatus("IA neural ativa · CUDA GPU", "#58E0C1");
        }
        else if (_isConnected)
            SetStatus("Rosto detectado · IA CUDA pronta", "#F2C879");
    }

    private void ToggleButton_Click(object sender, RoutedEventArgs e) => SetTracking(!_isTracking);

    private void CalibrateButton_Click(object sender, RoutedEventArgs e)
    {
        if (_isCalibrating)
        {
            CancelCalibration("Calibração cancelada.");
            return;
        }
        if (!_hasFace)
        {
            SetStatus("Aguarde a IA detectar seu rosto para calibrar", "#F2C879");
            return;
        }

        if (_isTracking) SetTracking(false);
        _calibrationXs.Clear();
        _calibrationYs.Clear();
        _calibrationStartedAt = DateTime.UtcNow;
        _isCalibrating = true;
        CalibrateButton.Content = "Cancelar calibração";
        SetStatus("Calibrando · mantenha a cabeça imóvel", "#F2C879");
        PositionText.Text = $"Amostras da calibração: 0/{CalibrationSampleTarget}";
    }

    private void CompleteCalibration()
    {
        if (!_isCalibrating || _calibrationXs.Count == 0 || _calibrationYs.Count == 0) return;
        _centerX = Median(_calibrationXs);
        _centerY = Median(_calibrationYs);
        _hasCalibration = true;
        _isCalibrating = false;
        CalibrateButton.Content = "◎   Calibrar posição central";

        // This calibrated head position is the absolute desktop center, not a relative offset.
        _smoothedX = VirtualScreenLeft + (VirtualScreenWidth - 1) / 2.0;
        _smoothedY = VirtualScreenTop + (VirtualScreenHeight - 1) / 2.0;
        SetCursorPos((int)Math.Round(_smoothedX), (int)Math.Round(_smoothedY));
        PositionText.Text = "Centro absoluto calibrado · cursor centralizado";
        SetStatus("Calibrado · este ponto é o centro absoluto", "#58E0C1");
        SaveSettings();
    }

    private void CancelCalibration(string message)
    {
        if (!_isCalibrating) return;
        _isCalibrating = false;
        _calibrationXs.Clear();
        _calibrationYs.Clear();
        CalibrateButton.Content = "◎   Calibrar posição central";
        PositionText.Text = message;
        SetStatus(message, "#F2C879");
    }

    private static double Median(IEnumerable<double> values)
    {
        var ordered = values.Order().ToArray();
        var middle = ordered.Length / 2;
        return ordered.Length % 2 == 0 ? (ordered[middle - 1] + ordered[middle]) / 2 : ordered[middle];
    }

    private async Task DisconnectCameraAsync()
    {
        if (_isCalibrating) CancelCalibration("Calibração cancelada.");
        SetTracking(false);
        _isConnected = false;
        await StopCameraWorkerAsync();
        _session?.Dispose();
        _session = null;
        _hasFace = false;
        CameraButton.Content = "Conectar câmera";
        ToggleButton.IsEnabled = false;
        CalibrateButton.IsEnabled = false;
        TargetFpsSlider.IsEnabled = true;
        RadarHint.Visibility = Visibility.Visible;
        RadarHint.Text = "Ligue a câmera para iniciar";
        FaceBadge.Text = "SEM ROSTO";
        FaceBadge.Foreground = (Brush)FindResource("MutedBrush");
        PositionText.Text = "Posição: —";
        ModeText.Text = "PAUSADO";
        SetStatus("Câmera desligada", "#78849D");
        UpdateRadar();
    }

    private async Task StopCameraWorkerAsync()
    {
        if (_cameraCancellation is not null)
        {
            await _cameraCancellation.CancelAsync();
            if (_cameraTask is not null)
            {
                try { await _cameraTask.WaitAsync(TimeSpan.FromSeconds(4)); } catch { }
            }
            _cameraCancellation.Dispose();
            _cameraCancellation = null;
            _cameraTask = null;
        }
    }

    private void HotkeyButton_Click(object sender, RoutedEventArgs e)
    {
        _waitingForKey = true;
        HotkeyButton.Content = "Pressione uma tecla…";
        HotkeyButton.Focus();
    }

    private void MainWindow_PreviewKeyDown(object sender, KeyEventArgs e)
    {
        if (!_waitingForKey) return;
        e.Handled = true;
        if (e.Key == Key.Escape || e.Key == Key.System && e.SystemKey == Key.Escape)
        {
            _waitingForKey = false;
            UpdateHotkeyLabels();
            return;
        }
        var key = e.Key == Key.System ? e.SystemKey : e.Key;
        if (key is Key.LeftCtrl or Key.RightCtrl or Key.LeftAlt or Key.RightAlt or Key.LeftShift or Key.RightShift or Key.LWin or Key.RWin) return;
        var vk = KeyInterop.VirtualKeyFromKey(key);
        if (vk == 0) return;
        if (_hotkeyRegistered) UnregisterHotKey(new WindowInteropHelper(this).Handle, HotkeyId);
        if (!RegisterHotKey(new WindowInteropHelper(this).Handle, HotkeyId, ModNoRepeat, (uint)vk))
        {
            _hotkeyRegistered = false;
            _waitingForKey = false;
            RegisterHotkey();
            UpdateHotkeyLabels();
            MessageBox.Show(this, "Essa tecla já está sendo usada por outro aplicativo. Escolha outra tecla.", "Atalho indisponível", MessageBoxButton.OK, MessageBoxImage.Warning);
            return;
        }
        _hotkey = vk;
        _hotkeyRegistered = true;
        _waitingForKey = false;
        UpdateHotkeyLabels();
        SaveSettings();
    }

    private void RegisterHotkey()
    {
        if (_source is null) return;
        if (_hotkeyRegistered) UnregisterHotKey(_source.Handle, HotkeyId);
        _hotkeyRegistered = RegisterHotKey(_source.Handle, HotkeyId, ModNoRepeat, (uint)_hotkey);
        if (!_hotkeyRegistered) SetStatus("Atalho indisponível · escolha outra tecla", "#F2C879");
    }

    private void UpdateHotkeyLabels()
    {
        var name = GetKeyName(_hotkey);
        HotkeyButton.Content = _waitingForKey ? "Pressione uma tecla…" : name;
        if (ToggleButton is not null)
            ToggleButton.Content = _isTracking ? $"Pausar mouse  ·  {name}" : $"Ativar mouse  ·  {name}";
    }

    private static string GetKeyName(int virtualKey) => KeyInterop.KeyFromVirtualKey(virtualKey).ToString();

    private void SettingsSlider_ValueChanged(object sender, RoutedPropertyChangedEventArgs<double> e)
    {
        if (SensitivitySlider is null || SmoothSlider is null) return;
        _sensitivity = SensitivitySlider.Value;
        _smooth = SmoothSlider.Value;
        SensitivityValue.Text = _sensitivity.ToString("0.0", CultureInfo.GetCultureInfo("pt-BR")) + "×";
        SmoothValue.Text = _smooth.ToString("0.00", CultureInfo.GetCultureInfo("pt-BR"));
        SaveSettings();
    }

    private void TargetFpsSlider_ValueChanged(object sender, RoutedPropertyChangedEventArgs<double> e)
    {
        if (TargetFpsSlider is null || TargetFpsValue is null) return;
        _targetFps = Math.Clamp((int)Math.Round(TargetFpsSlider.Value), 15, 120);
        TargetFpsValue.Text = $"{_targetFps} FPS";
        FpsStatusText.Text = _isConnected
            ? "Desconecte e reconecte a câmera para aplicar a nova taxa."
            : "A webcam será testada ao conectar; a inferência pode ficar abaixo da meta.";
        SaveSettings();
    }

    private void InversionCheckBox_Changed(object sender, RoutedEventArgs e)
    {
        if (InvertXCheckBox is null || InvertYCheckBox is null) return;
        _invertX = InvertXCheckBox.IsChecked == true;
        _invertY = InvertYCheckBox.IsChecked == true;
        SaveSettings();
    }

    private void LoadSettings()
    {
        try
        {
            if (!File.Exists(_settingsPath)) return;
            var settings = JsonSerializer.Deserialize<UserSettings>(File.ReadAllText(_settingsPath));
            if (settings is null) return;
            _hotkey = settings.Hotkey is >= 8 and <= 254 ? settings.Hotkey : 0x77;
            _sensitivity = Math.Clamp(settings.Sensitivity, .5, 2.0);
            _smooth = Math.Clamp(settings.Smooth, .1, .8);
            _centerX = Math.Clamp(settings.CenterX, .05, .95);
            _centerY = Math.Clamp(settings.CenterY, .05, .95);
            _hasCalibration = settings.HasCalibration;
            _invertX = settings.InvertX;
            _invertY = settings.InvertY;
            _targetFps = settings.TargetFps is >= 15 and <= 120 ? settings.TargetFps : 120;
            SensitivitySlider.Value = _sensitivity;
            SmoothSlider.Value = _smooth;
            TargetFpsSlider.Value = _targetFps;
            InvertXCheckBox.IsChecked = _invertX;
            InvertYCheckBox.IsChecked = _invertY;
        }
        catch { }
    }

    private void SaveSettings()
    {
        try
        {
            Directory.CreateDirectory(Path.GetDirectoryName(_settingsPath)!);
            File.WriteAllText(_settingsPath, JsonSerializer.Serialize(new UserSettings(_hotkey, _sensitivity, _smooth, _centerX, _centerY, _hasCalibration, _invertX, _invertY, _targetFps), _jsonOptions));
        }
        catch { }
    }

    private static void AddCudaRuntimeSearchPath()
    {
        var runtimeRoot = Path.Combine(AppContext.BaseDirectory, "cuda-runtime");
        if (!Directory.Exists(runtimeRoot)) return;
        var directories = Directory.GetDirectories(runtimeRoot, "*", SearchOption.AllDirectories)
            .Prepend(runtimeRoot);
        var currentPath = Environment.GetEnvironmentVariable("PATH") ?? string.Empty;
        Environment.SetEnvironmentVariable("PATH", string.Join(Path.PathSeparator, directories) + Path.PathSeparator + currentPath, EnvironmentVariableTarget.Process);
    }

    private string ExplainStartupError(Exception ex)
    {
        var message = ex.GetBaseException().Message;
        if (message.Contains("CUDA", StringComparison.OrdinalIgnoreCase) || message.Contains("cudnn", StringComparison.OrdinalIgnoreCase) || message.Contains("cublas", StringComparison.OrdinalIgnoreCase) || message.Contains("provider", StringComparison.OrdinalIgnoreCase))
            return "O runtime CUDA da NVIDIA não carregou. Este pacote foi preparado para CUDA 13 + cuDNN 9 e exige driver NVIDIA compatível (RTX 5060 / Blackwell). Instale/atualize o driver NVIDIA e extraia o pacote completo de distribuição, incluindo a pasta cuda-runtime.\n\nDetalhe: " + message;
        if (message.Contains("OpenCvSharp", StringComparison.OrdinalIgnoreCase) || message.Contains("opencv", StringComparison.OrdinalIgnoreCase))
            return "O runtime de captura OpenCV não carregou. Extraia o ZIP completo; não execute o EXE isolado.\n\nDetalhe: " + message;
        return message + "\n\nConfira a webcam, a conexão com a internet para baixar o modelo e a permissão de câmera do Windows.";
    }

    private void ReportCameraFps(double measuredFps, double driverReportedFps, int requestedFps)
    {
        var actual = measuredFps.ToString("0.0", CultureInfo.GetCultureInfo("pt-BR"));
        var driver = driverReportedFps > 0 ? $" · driver informa {driverReportedFps:0} FPS" : string.Empty;
        if (measuredFps + 2 < requestedFps)
        {
            FpsStatusText.Text = $"Aviso: webcam entregou {actual}/{requestedFps} FPS{driver}. Reduza a meta ou use uma câmera mais rápida.";
            SetStatus($"Webcam abaixo da meta ({actual}/{requestedFps} FPS)", "#F2C879");
        }
        else
        {
            FpsStatusText.Text = $"Webcam: {actual}/{requestedFps} FPS medidos{driver} · medindo IA…";
        }
    }

    private void ReportInferenceFps(double measuredFps)
    {
        if (!_isConnected) return;
        var camera = _measuredCameraFps.ToString("0.0", CultureInfo.GetCultureInfo("pt-BR"));
        var inference = measuredFps.ToString("0.0", CultureInfo.GetCultureInfo("pt-BR"));
        if (_measuredCameraFps + 2 < _targetFps)
        {
            FpsStatusText.Text = $"Aviso: webcam {camera}/{_targetFps} FPS · IA {inference} FPS. A câmera não alcança a meta.";
            SetStatus($"Webcam abaixo da meta ({camera}/{_targetFps} FPS)", "#F2C879");
        }
        else if (measuredFps + 2 < _targetFps)
        {
            FpsStatusText.Text = $"Webcam: {camera}/{_targetFps} FPS · IA: {inference}/{_targetFps} FPS. A inferência não alcança a meta.";
        }
        else
        {
            FpsStatusText.Text = $"Webcam: {camera} FPS · IA: {inference}/{_targetFps} FPS.";
        }
    }

    private void SetStatus(string text, string color)
    {
        StatusText.Text = text;
        StatusDot.Fill = (Brush)new BrushConverter().ConvertFromString(color)!;
    }

    private void RadarCanvas_SizeChanged(object sender, SizeChangedEventArgs e) => UpdateRadarSize();
    private void UpdateRadarSize()
    {
        if (RadarCanvas is null) return;
        var width = RadarCanvas.ActualWidth;
        var height = RadarCanvas.ActualHeight;
        if (width < 10 || height < 10) return;
        CrossH.X2 = width;
        CrossH.Y1 = CrossH.Y2 = height / 2;
        CrossV.X1 = CrossV.X2 = width / 2;
        CrossV.Y2 = height;
        RadarZone.Width = width * .27;
        RadarZone.Height = height * .34;
        Canvas.SetLeft(RadarZone, (width - RadarZone.Width) / 2);
        Canvas.SetTop(RadarZone, (height - RadarZone.Height) / 2);
        UpdateRadar();
    }

    private void UpdateRadar()
    {
        if (RadarCanvas is null || RadarCanvas.ActualWidth < 10) return;
        FaceHalo.Visibility = _hasFace ? Visibility.Visible : Visibility.Collapsed;
        FaceDot.Visibility = _hasFace ? Visibility.Visible : Visibility.Collapsed;
        if (!_hasFace) return;
        var w = RadarCanvas.ActualWidth;
        var h = RadarCanvas.ActualHeight;
        Canvas.SetLeft(FaceHalo, Math.Clamp(_faceX * w - 18, 0, w - 36));
        Canvas.SetTop(FaceHalo, Math.Clamp(_faceY * h - 18, 0, h - 36));
        Canvas.SetLeft(FaceDot, Math.Clamp(_faceX * w - 5, 0, w - 10));
        Canvas.SetTop(FaceDot, Math.Clamp(_faceY * h - 5, 0, h - 10));
    }

    private void Window_Closing(object? sender, System.ComponentModel.CancelEventArgs e)
    {
        if (_source is not null && _hotkeyRegistered) UnregisterHotKey(_source.Handle, HotkeyId);
        _source?.RemoveHook(WindowHook);
        SaveSettings();
        _cameraCancellation?.Cancel();
        _session?.Dispose();
    }

    [DllImport("user32.dll", SetLastError = true)] private static extern bool RegisterHotKey(IntPtr hWnd, int id, int modifiers, uint virtualKey);
    [DllImport("user32.dll", SetLastError = true)] private static extern bool UnregisterHotKey(IntPtr hWnd, int id);
    [DllImport("user32.dll", SetLastError = true)] private static extern bool SetCursorPos(int x, int y);
    [DllImport("user32.dll")] private static extern int GetSystemMetrics(int index);
    private static int VirtualScreenLeft => GetSystemMetrics(76);
    private static int VirtualScreenTop => GetSystemMetrics(77);
    private static int VirtualScreenWidth => Math.Max(1, GetSystemMetrics(78));
    private static int VirtualScreenHeight => Math.Max(1, GetSystemMetrics(79));
    private static double CursorPositionX => VirtualScreenLeft + VirtualScreenWidth / 2.0;
    private static double CursorPositionY => VirtualScreenTop + VirtualScreenHeight / 2.0;

    private sealed record UserSettings(int Hotkey, double Sensitivity, double Smooth, double CenterX, double CenterY, bool HasCalibration, bool InvertX, bool InvertY, int TargetFps = 120);
    private sealed record Detection(double X1, double Y1, double X2, double Y2, float Score);
    private readonly record struct FaceHit(double X, double Y, float Score);
}
