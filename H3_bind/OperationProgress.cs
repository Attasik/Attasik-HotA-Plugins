using System;
using System.ComponentModel;
using System.Drawing;
using System.Windows.Forms;

internal sealed class OperationProgress : Form
{
    private readonly ProgressBar bar;
    private readonly Label description;
    private readonly string message;

    private OperationProgress(string message)
    {
        this.message = message;
        Text = "H3 Artifact Bind";
        ClientSize = new Size(430, 92);
        FormBorderStyle = FormBorderStyle.FixedDialog;
        ControlBox = false;
        StartPosition = FormStartPosition.CenterScreen;
        TopMost = true;
        AutoScaleMode = AutoScaleMode.Font;
        description = new Label { AutoSize = true, Text = message, Location = new Point(16, 16) };
        bar = new ProgressBar
        {
            Location = new Point(16, 48), Width = 398, Height = 20,
            Style = ProgressBarStyle.Marquee, MarqueeAnimationSpeed = 25
        };
        Controls.Add(description);
        Controls.Add(bar);
    }

    internal static void Run(string message, Action<Action<int?>> operation)
    {
        using (var window = new OperationProgress(message))
        using (var worker = new BackgroundWorker { WorkerReportsProgress = true })
        {
            Exception failure = null;
            worker.DoWork += (sender, args) => operation(percent => worker.ReportProgress(percent ?? -1));
            worker.ProgressChanged += (sender, args) => window.Report(args.ProgressPercentage);
            worker.RunWorkerCompleted += (sender, args) =>
            {
                failure = args.Error;
                window.Close();
            };
            window.Shown += (sender, args) => worker.RunWorkerAsync();
            window.FormClosing += (sender, args) => args.Cancel = worker.IsBusy;
            window.ShowDialog();
            if (failure != null)
                throw new InvalidOperationException(failure.Message, failure);
        }
    }

    private void Report(int percent)
    {
        if (percent < 0)
        {
            bar.Style = ProgressBarStyle.Marquee;
            description.Text = message;
            return;
        }
        bar.Style = ProgressBarStyle.Continuous;
        bar.Value = Math.Max(0, Math.Min(100, percent));
        description.Text = message + " " + bar.Value + "%";
    }
}
