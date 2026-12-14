param(
    [string]$Output = (Join-Path $PSScriptRoot '../src/app.ico'),
    [string]$Preview
)

$ErrorActionPreference = 'Stop'
Add-Type -AssemblyName System.Drawing
Add-Type -ReferencedAssemblies System.Drawing -TypeDefinition @'
using System;
using System.Drawing;
using System.Drawing.Drawing2D;
using System.Drawing.Imaging;
using System.IO;

public static class AppIconArtwork
{
    private static GraphicsPath Face()
    {
        var path = new GraphicsPath();
        path.StartFigure();
        path.AddLine(9, 4, 30, 4);
        path.AddBezier(30, 4, 32, 4, 33.7f, 4.7f, 35, 6);
        path.AddLine(35, 6, 43, 14);
        path.AddBezier(43, 14, 44.3f, 15.3f, 45, 17, 45, 19);
        path.AddLine(45, 19, 45, 35.5f);
        path.AddBezier(45, 35.5f, 45, 39.1f, 42.1f, 42, 38.5f, 42);
        path.AddLine(38.5f, 42, 17.5f, 42);
        path.AddBezier(17.5f, 42, 15.6f, 42, 14, 41.3f, 12.6f, 40);
        path.AddLine(12.6f, 40, 5, 32.4f);
        path.AddBezier(5, 32.4f, 3.7f, 31.1f, 3, 29.4f, 3, 27.5f);
        path.AddLine(3, 27.5f, 3, 10);
        path.AddBezier(3, 10, 3, 6.7f, 5.7f, 4, 9, 4);
        path.CloseFigure();
        return path;
    }

    private static Bitmap Render(int size)
    {
        const int supersample = 4;
        using (var master = new Bitmap(size * supersample, size * supersample, PixelFormat.Format32bppPArgb))
        {
            using (var canvas = Graphics.FromImage(master))
            using (var face = Face())
            using (var shadow = new SolidBrush(Color.FromArgb(235, 70, 21, 33)))
            using (var bevel = new Pen(Color.FromArgb(117, 255, 202, 172), 0.8f))
            using (var fill = new LinearGradientBrush(new RectangleF(0, 0, 48, 48),
                Color.FromArgb(255, 142, 106), Color.FromArgb(215, 45, 68), 55f))
            using (var rail = new Pen(Color.FromArgb(40, 24, 34), size <= 24 ? 3.8f : 3.1f))
            using (var knob = new SolidBrush(rail.Color))
            using (var center = new SolidBrush(Color.FromArgb(255, 236, 215)))
            {
                canvas.SmoothingMode = SmoothingMode.AntiAlias;
                canvas.ScaleTransform(master.Width / 48f, master.Height / 48f);
                var saved = canvas.Save();
                canvas.TranslateTransform(0, 2.4f);
                canvas.FillPath(shadow, face);
                canvas.Restore(saved);
                canvas.FillPath(fill, face);
                if (size >= 32) canvas.DrawPath(bevel, face);
                rail.StartCap = rail.EndCap = LineCap.Round;
                DrawFader(canvas, rail, knob, center, 16.7f, 28.5f);
                DrawFader(canvas, rail, knob, center, 29.4f, 19.5f);
            }
            var result = new Bitmap(size, size, PixelFormat.Format32bppArgb);
            using (var canvas = Graphics.FromImage(result))
            {
                canvas.CompositingMode = CompositingMode.SourceCopy;
                canvas.InterpolationMode = InterpolationMode.HighQualityBicubic;
                canvas.PixelOffsetMode = PixelOffsetMode.Half;
                canvas.DrawImage(master, new Rectangle(0, 0, size, size),
                    new Rectangle(0, 0, master.Width, master.Height), GraphicsUnit.Pixel);
            }
            return result;
        }
    }

    private static void DrawFader(Graphics canvas, Pen rail, Brush knob, Brush center, float y, float x)
    {
        canvas.DrawLine(rail, 12, y, 36, y);
        canvas.FillEllipse(knob, x - 5, y - 5, 10, 10);
        canvas.FillEllipse(center, x - 2.45f, y - 2.45f, 4.9f, 4.9f);
    }

    private static byte[] Frame(int size, string preview)
    {
        using (var bitmap = Render(size))
        using (var frame = new MemoryStream())
        using (var output = new BinaryWriter(frame))
        {
            if (size == 256)
            {
                bitmap.Save(frame, ImageFormat.Png);
                if (!String.IsNullOrEmpty(preview)) File.WriteAllBytes(preview, frame.ToArray());
                return frame.ToArray();
            }

            var maskStride = ((size + 31) / 32) * 4;
            var mask = new byte[maskStride * size];
            output.Write(40);
            output.Write(size);
            output.Write(size * 2);
            output.Write((ushort)1);
            output.Write((ushort)32);
            for (int i = 0; i < 6; ++i) output.Write(0);
            for (int row = 0; row < size; ++row)
            {
                for (int x = 0; x < size; ++x)
                {
                    var pixel = bitmap.GetPixel(x, size - 1 - row);
                    output.Write(pixel.B);
                    output.Write(pixel.G);
                    output.Write(pixel.R);
                    output.Write(pixel.A);
                    if (pixel.A == 0) mask[row * maskStride + x / 8] |= (byte)(0x80 >> (x % 8));
                }
            }
            output.Write(mask);
            return frame.ToArray();
        }
    }

    public static void Save(string path, string preview)
    {
        int[] sizes = { 16, 20, 24, 28, 32, 36, 40, 48, 64, 72, 96, 128, 256 };
        var frames = Array.ConvertAll(sizes, size => Frame(size, preview));
        using (var file = new BinaryWriter(File.Create(path)))
        {
            file.Write((ushort)0);
            file.Write((ushort)1);
            file.Write((ushort)sizes.Length);
            int offset = 6 + 16 * sizes.Length;
            for (int i = 0; i < sizes.Length; ++i)
            {
                byte dimension = (byte)(sizes[i] % 256);
                file.Write(dimension);
                file.Write(dimension);
                file.Write((ushort)0);
                file.Write((ushort)1);
                file.Write((ushort)32);
                file.Write(frames[i].Length);
                file.Write(offset);
                offset += frames[i].Length;
            }
            foreach (var frame in frames) file.Write(frame);
        }
    }
}
'@

$iconPath = $ExecutionContext.SessionState.Path.GetUnresolvedProviderPathFromPSPath($Output)
$previewPath = if ($Preview) { $ExecutionContext.SessionState.Path.GetUnresolvedProviderPathFromPSPath($Preview) } else { '' }
[AppIconArtwork]::Save($iconPath, $previewPath)
