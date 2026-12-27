import React, { useEffect, useRef, useState } from 'react';
import { AlertCircle, CheckCircle2, Download, FileArchive, LockKeyhole, Upload } from 'lucide-react';
import { Footer } from '../components/Footer';
import { Navbar } from '../components/Navbar';
import type { FontCharset, FontConverterResponse } from '../workers/fontConverterProtocol';

interface FontConverterPageProps {
  basePath?: string;
}

export const FontConverterPage: React.FC<FontConverterPageProps> = ({ basePath = '/gotv/' }) => {
  const [file, setFile] = useState<File | null>(null);
  const [charset, setCharset] = useState<FontCharset>(2);
  const [busy, setBusy] = useState(false);
  const [status, setStatus] = useState('');
  const [error, setError] = useState('');
  const [downloadUrl, setDownloadUrl] = useState('');
  const [downloadName, setDownloadName] = useState('');
  const workerRef = useRef<Worker | null>(null);

  const terminateWorker = () => {
    if (workerRef.current) {
      workerRef.current.terminate();
      workerRef.current = null;
    }
  };

  useEffect(() => () => {
    terminateWorker();
  }, []);

  useEffect(() => () => {
    if (downloadUrl) URL.revokeObjectURL(downloadUrl);
  }, [downloadUrl]);

  const selectFile = (selected: File | null) => {
    terminateWorker();
    setFile(selected);
    setStatus('');
    setError('');
    setDownloadUrl('');
  };

  const convert = async () => {
    if (!file || busy) return;
    terminateWorker();
    setBusy(true);
    setError('');
    setStatus('Reading ZIP file…');
    setDownloadUrl('');
    let worker: Worker;
    try {
      worker = new Worker(new URL('../workers/fontConverter.worker.ts', import.meta.url), {
        type: 'module',
      });
    } catch (caught) {
      setBusy(false);
      setStatus('');
      setError(caught instanceof Error ? caught.message : 'Web Workers are not available.');
      return;
    }
    workerRef.current = worker;

    worker.onmessage = (event: MessageEvent<FontConverterResponse>) => {
      if (workerRef.current !== worker) return;
      const response = event.data;
      if (response.type === 'progress') {
        setStatus(response.message);
        return;
      }
      terminateWorker();
      setBusy(false);
      if (response.type === 'error') {
        setError(response.message);
        setStatus('');
        return;
      }
      const url = URL.createObjectURL(new Blob([response.archive], { type: 'application/zip' }));
      setDownloadUrl(url);
      const stem = file.name.replace(/\.zip$/i, '').replace(/[^\w.-]+/g, '-');
      setDownloadName(`${stem}-${['TCVN3', 'VNI', 'VIQR'][charset - 1]}.zip`);
      setStatus(`Converted ${response.fontCount} font variants from ${response.family}.`);
    };

    worker.onerror = (event) => {
      if (workerRef.current !== worker) return;
      terminateWorker();
      setBusy(false);
      setStatus('');
      setError(event.message || 'An unexpected error occurred while converting fonts.');
    };

    try {
      const archive = await file.arrayBuffer();
      if (workerRef.current !== worker) return;
      worker.postMessage({
        type: 'convert',
        archive,
        fileName: file.name,
        charset,
        wasmUrl: `${basePath}font-converter.wasm`,
      }, [archive]);
    } catch (caught) {
      if (workerRef.current !== worker) return;
      terminateWorker();
      setBusy(false);
      setStatus('');
      setError(caught instanceof Error ? caught.message : 'Could not read the selected ZIP file.');
    }
  };

  return (
    <div className="min-h-screen flex flex-col bg-[#faf7f2] text-[#2b2320]">
      <Navbar basePath={basePath} active="font-converter" />
      <main className="flex-1 max-w-4xl mx-auto px-4 py-8 sm:py-12 w-full">
        <nav className="text-xs text-stone-500 mb-6 flex items-center gap-1.5 font-medium">
          <a href={basePath} className="hover:text-red-700">Trang chủ</a>
          <span aria-hidden="true">&rsaquo;</span>
          <span className="text-stone-900 font-bold">Chuyển đổi font</span>
        </nav>

        <header className="text-center mb-9">
          <div className="inline-flex items-center gap-2 px-3 py-1 rounded-full bg-red-100 text-red-800 text-xs font-bold mb-3">
            <FileArchive className="w-4 h-4" />
            <span>Chạy hoàn toàn trong trình duyệt</span>
          </div>
          <h1 className="text-3xl sm:text-4xl font-black text-stone-900 mb-3">
            Chuyển đổi bộ font Việt
          </h1>
          <p className="text-stone-600 text-sm sm:text-base max-w-2xl mx-auto">
            Tải lên ZIP chứa các biến thể TTF/OTF của cùng một family để tạo bộ font TCVN3,
            VNI Windows hoặc VIQR. Font được xử lý ngay trên thiết bị của bạn.
          </p>
        </header>

        <section className="bg-white rounded-3xl border border-stone-200 p-5 sm:p-8 shadow-sm">
          <label
            htmlFor="font-zip"
            className="flex flex-col items-center justify-center gap-3 min-h-48 rounded-2xl border-2 border-dashed border-stone-300 bg-stone-50 hover:bg-red-50/40 hover:border-red-300 transition cursor-pointer text-center px-4"
          >
            <span className="w-12 h-12 rounded-2xl bg-red-100 text-red-700 flex items-center justify-center">
              <Upload className="w-6 h-6" />
            </span>
            <span>
              <span className="block font-bold text-stone-900">
                {file ? file.name : 'Chọn file ZIP font'}
              </span>
              <span className="block mt-1 text-xs text-stone-500">
                ZIP tối đa 100 MiB, chứa font TTF/OTF và một file giấy phép
              </span>
            </span>
            <input
              id="font-zip"
              type="file"
              accept=".zip,application/zip"
              className="sr-only"
              disabled={busy}
              onChange={(event) => selectFile(event.currentTarget.files?.[0] ?? null)}
            />
          </label>

          <div className="grid gap-5 sm:grid-cols-[1fr_auto] sm:items-end mt-6">
            <label className="block text-sm font-semibold text-stone-800">
              Bảng mã đầu ra
              <select
                value={charset}
                disabled={busy}
                onChange={(event) => {
                  setCharset(Number(event.currentTarget.value) as FontCharset);
                  setStatus('');
                  setError('');
                  setDownloadUrl('');
                }}
                className="mt-2 block w-full rounded-xl border border-stone-300 bg-white px-3 py-3 text-sm focus:outline-none focus:border-red-600 focus:ring-2 focus:ring-red-100"
              >
                <option value={1}>TCVN3 (ABC)</option>
                <option value={2}>VNI Windows</option>
                <option value={3}>VIQR</option>
              </select>
            </label>
            <button
              type="button"
              disabled={!file || busy}
              onClick={convert}
              className="inline-flex items-center justify-center gap-2 rounded-xl bg-red-700 hover:bg-red-800 disabled:bg-stone-300 disabled:text-stone-500 text-white font-bold px-5 py-3 transition shadow-sm"
            >
              <FileArchive className="w-4 h-4" />
              {busy ? 'Đang chuyển đổi…' : 'Tạo bộ font'}
            </button>
          </div>

          <div className="mt-5 rounded-xl bg-stone-50 border border-stone-200 p-4 text-xs sm:text-sm text-stone-600 flex gap-3">
            <LockKeyhole className="w-4 h-4 shrink-0 text-emerald-700 mt-0.5" />
            <p>
              File không được tải lên máy chủ. ZIP cần có font thuộc cùng một family và giấy phép
              dùng chung; kết quả giữ các tài liệu khác và chỉ đóng gói một file LICENSE.txt.
            </p>
          </div>

          {status && (
            <div className="mt-5 flex items-start gap-2 text-sm text-stone-700" role="status" aria-live="polite">
              {downloadUrl
                ? <CheckCircle2 className="w-5 h-5 shrink-0 text-emerald-700" />
                : <span className="mt-2 w-2 h-2 rounded-full bg-red-600 animate-pulse shrink-0" />}
              <span>{status}</span>
            </div>
          )}
          {error && (
            <div className="mt-5 flex items-start gap-2 text-sm text-red-800" role="alert">
              <AlertCircle className="w-5 h-5 shrink-0" />
              <span>{error}</span>
            </div>
          )}
          {downloadUrl && (
            <a
              href={downloadUrl}
              download={downloadName}
              className="mt-5 inline-flex items-center justify-center gap-2 rounded-xl bg-stone-900 hover:bg-stone-800 text-white font-bold px-5 py-3 transition"
            >
              <Download className="w-4 h-4" />
              Tải ZIP đã chuyển đổi
            </a>
          )}
        </section>

        <aside className="mt-6 grid gap-3 sm:grid-cols-3 text-xs text-stone-600">
          <p className="bg-white/70 border border-stone-200 rounded-xl p-4">
            <strong className="block text-stone-900 mb-1">Các biến thể</strong>
            Hỗ trợ Regular, Bold, Italic và các kiểu khác trong cùng family.
          </p>
          <p className="bg-white/70 border border-stone-200 rounded-xl p-4">
            <strong className="block text-stone-900 mb-1">Tương thích</strong>
            Bảo toàn glyph và shaping; thêm cmap cùng GSUB cho dấu tiếng Việt.
          </p>
          <p className="bg-white/70 border border-stone-200 rounded-xl p-4">
            <strong className="block text-stone-900 mb-1">Giới hạn</strong>
            Tối đa 64 font, 100 MiB ZIP và 256 MiB dữ liệu sau giải nén.
          </p>
        </aside>
      </main>
      <Footer basePath={basePath} />
    </div>
  );
};
