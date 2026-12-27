import { Unzip, UnzipInflate, UnzipPassThrough, zipSync } from 'fflate';
import type { FontConverterRequest, FontConverterResponse } from './fontConverterProtocol';

const MAX_ARCHIVE_SIZE = 100 * 1024 * 1024;
const MAX_EXPANDED_SIZE = 256 * 1024 * 1024;
const MAX_FONT_SIZE = 128 * 1024 * 1024;
const MAX_ENTRIES = 300;
const MAX_FONTS = 64;

interface ZipEntry {
  name: string;
  compressedSize: number;
  expandedSize: number;
  method: number;
  directory: boolean;
}

interface FontWasmExports {
  memory: WebAssembly.Memory;
  font_wasm_alloc(size: number): number;
  font_wasm_convert(input: number, length: number, charset: number): number;
  font_wasm_output_length(): number;
  font_wasm_error(): number;
  font_wasm_family(): number;
}

const workerScope = self as typeof globalThis & {
  onmessage: ((event: MessageEvent<FontConverterRequest>) => void) | null;
  postMessage(message: FontConverterResponse, transfer?: Transferable[]): void;
};

function fail(message: string): never {
  throw new Error(message);
}

function readU16(bytes: Uint8Array, offset: number): number {
  return bytes[offset] | (bytes[offset + 1] << 8);
}

function readU32(bytes: Uint8Array, offset: number): number {
  return (bytes[offset] | (bytes[offset + 1] << 8) |
    (bytes[offset + 2] << 16) | (bytes[offset + 3] << 24)) >>> 0;
}

function decodeFileName(bytes: Uint8Array, utf8: boolean): string {
  if (!utf8 && bytes.some((byte) => byte > 0x7f)) {
    fail('ZIP file names must use UTF-8 encoding.');
  }
  try {
    return new TextDecoder(utf8 ? 'utf-8' : 'ascii', { fatal: true }).decode(bytes);
  } catch {
    return fail('ZIP contains an invalid file name encoding.');
  }
}

function validatePath(name: string): void {
  if (!name || name.startsWith('/') || name.includes('\\') || name.includes(':') ||
      name.includes('\0')) {
    fail(`ZIP contains an unsafe path: ${name || '(empty)'}`);
  }
  const parts = name.split('/');
  if (parts.some((part, index) => !part && index !== parts.length - 1 ||
      part === '.' || part === '..')) {
    fail(`ZIP contains an unsafe path: ${name}`);
  }
}

function inspectZip(bytes: Uint8Array): ZipEntry[] {
  if (bytes.length > MAX_ARCHIVE_SIZE) {
    fail('ZIP exceeds the 100 MiB upload limit.');
  }
  const minimum = Math.max(0, bytes.length - 22 - 0xffff);
  let eocd = -1;
  for (let offset = bytes.length - 22; offset >= minimum; --offset) {
    if (readU32(bytes, offset) === 0x06054b50) {
      const commentLength = readU16(bytes, offset + 20);
      if (offset + 22 + commentLength === bytes.length) {
        eocd = offset;
        break;
      }
    }
  }
  if (eocd < 0) fail('The selected file is not a valid ZIP archive.');

  const disk = readU16(bytes, eocd + 4);
  const centralDisk = readU16(bytes, eocd + 6);
  const diskEntries = readU16(bytes, eocd + 8);
  const entryCount = readU16(bytes, eocd + 10);
  const centralSize = readU32(bytes, eocd + 12);
  const centralOffset = readU32(bytes, eocd + 16);
  if (disk || centralDisk || diskEntries !== entryCount ||
      entryCount === 0xffff || centralSize === 0xffffffff ||
      centralOffset === 0xffffffff || entryCount > MAX_ENTRIES ||
      centralOffset + centralSize > eocd) {
    fail('Multi-disk, ZIP64, or oversized ZIP archives are not supported.');
  }

  const decoder = new TextDecoder('utf-8', { fatal: true });
  const entries: ZipEntry[] = [];
  const names = new Set<string>();
  let expandedTotal = 0;
  let compressedTotal = 0;
  let offset = centralOffset;
  for (let index = 0; index < entryCount; ++index) {
    if (offset + 46 > eocd || readU32(bytes, offset) !== 0x02014b50) {
      fail('ZIP central directory is malformed.');
    }
    const madeBy = readU16(bytes, offset + 4);
    const flags = readU16(bytes, offset + 8);
    const method = readU16(bytes, offset + 10);
    const compressedSize = readU32(bytes, offset + 20);
    const expandedSize = readU32(bytes, offset + 24);
    const nameLength = readU16(bytes, offset + 28);
    const extraLength = readU16(bytes, offset + 30);
    const commentLength = readU16(bytes, offset + 32);
    const diskStart = readU16(bytes, offset + 34);
    const attributes = readU32(bytes, offset + 38);
    const recordLength = 46 + nameLength + extraLength + commentLength;
    if (offset + recordLength > eocd || diskStart ||
        compressedSize === 0xffffffff || expandedSize === 0xffffffff ||
        (flags & (1 | 0x40)) || (method !== 0 && method !== 8)) {
      fail('ZIP contains an encrypted, ZIP64, or unsupported entry.');
    }

    const nameBytes = bytes.subarray(offset + 46, offset + 46 + nameLength);
    let name: string;
    try {
      name = (flags & 0x800)
        ? decoder.decode(nameBytes)
        : decodeFileName(nameBytes, false);
    } catch {
      fail('ZIP contains an invalid file name encoding.');
    }
    validatePath(name);
    const normalizedName = name.toLocaleLowerCase('en-US');
    if (names.has(normalizedName)) fail(`ZIP contains duplicate paths: ${name}`);
    names.add(normalizedName);

    let extraOffset = offset + 46 + nameLength;
    const extraEnd = extraOffset + extraLength;
    while (extraOffset < extraEnd) {
      if (extraOffset + 4 > extraEnd) fail('ZIP extra fields are malformed.');
      const field = readU16(bytes, extraOffset);
      const fieldLength = readU16(bytes, extraOffset + 2);
      if (extraOffset + 4 + fieldLength > extraEnd || field === 1) {
        fail('ZIP64 or malformed ZIP extra fields are not supported.');
      }
      extraOffset += 4 + fieldLength;
    }

    const unixHost = (madeBy >>> 8) === 3;
    const unixMode = attributes >>> 16;
    const fileType = unixMode & 0xf000;
    if (unixHost && fileType && fileType !== 0x8000 && fileType !== 0x4000) {
      fail(`ZIP contains a non-regular file: ${name}`);
    }
    const directory = name.endsWith('/') || (attributes & 0x10) !== 0;
    if (expandedSize > (name.toLowerCase().endsWith('.ttf') ||
      name.toLowerCase().endsWith('.otf') ? MAX_FONT_SIZE : MAX_EXPANDED_SIZE)) {
      fail(`ZIP entry exceeds the permitted size: ${name}`);
    }
    expandedTotal += expandedSize;
    compressedTotal += compressedSize;
    if (expandedTotal > MAX_EXPANDED_SIZE || compressedTotal > MAX_ARCHIVE_SIZE) {
      fail('ZIP expanded contents exceed the 256 MiB processing limit.');
    }
    entries.push({ name, compressedSize, expandedSize, method, directory });
    offset += recordLength;
  }
  if (offset !== centralOffset + centralSize) {
    fail('ZIP central directory size does not match its entries.');
  }
  return entries;
}

function extractZip(bytes: Uint8Array, entries: ZipEntry[]): Map<string, Uint8Array> {
  const expected = new Map(entries.map((entry) => [entry.name, entry]));
  const extracted = new Map<string, Uint8Array>();
  let extractedCount = 0;
  let totalBytes = 0;
  let extractionError: Error | undefined;
  const unzip = new Unzip((file) => {
    const entry = expected.get(file.name);
    if (!entry || file.compression !== entry.method) {
      extractionError = new Error(`ZIP entry metadata does not match: ${file.name}`);
      return;
    }
    const chunks: Uint8Array[] = [];
    let fileSize = 0;
    file.ondata = (error, chunk, final) => {
      if (error) {
        extractionError = new Error(`Could not extract ${file.name}: ${error.message}`);
        return;
      }
      if (!extractionError) {
        fileSize += chunk.length;
        totalBytes += chunk.length;
        if (fileSize > entry.expandedSize || totalBytes > MAX_EXPANDED_SIZE) {
          extractionError = new Error(`ZIP expands beyond its declared size: ${file.name}`);
          file.terminate();
        } else if (chunk.length) {
          chunks.push(chunk.slice());
        }
      }
      if (final) {
        if (!extractionError && fileSize !== entry.expandedSize) {
          extractionError = new Error(`ZIP entry size mismatch: ${file.name}`);
        }
        if (!extractionError) {
          const output = new Uint8Array(fileSize);
          let outputOffset = 0;
          for (const part of chunks) {
            output.set(part, outputOffset);
            outputOffset += part.length;
          }
          extracted.set(file.name, output);
          extractedCount++;
        }
      }
    };
    try {
      file.start();
    } catch (error) {
      extractionError = error instanceof Error ? error : new Error('ZIP decompression failed.');
    }
  });
  unzip.register(UnzipPassThrough);
  unzip.register(UnzipInflate);
  try {
    unzip.push(bytes, true);
  } catch (error) {
    extractionError = error instanceof Error ? error : new Error('ZIP decompression failed.');
  }
  if (extractionError) throw extractionError;
  if (extractedCount !== entries.length) fail('ZIP archive is incomplete or malformed.');
  return extracted;
}

function readCString(memory: WebAssembly.Memory, pointer: number): string {
  if (!pointer) return '';
  const bytes = new Uint8Array(memory.buffer);
  let end = pointer;
  while (end < bytes.length && bytes[end]) end++;
  if (end === bytes.length) fail('Font converter returned an invalid string.');
  return new TextDecoder().decode(bytes.subarray(pointer, end));
}

async function convertFont(
  wasmModule: WebAssembly.Module,
  source: Uint8Array,
  charset: number
): Promise<{ bytes: Uint8Array; family: string }> {
  const instance = await WebAssembly.instantiate(wasmModule, {});
  const exports = instance.exports as unknown as FontWasmExports;
  const inputPointer = exports.font_wasm_alloc(source.length);
  if (!inputPointer) fail('Could not allocate WebAssembly memory for the font.');
  new Uint8Array(exports.memory.buffer, inputPointer, source.length).set(source);
  const outputPointer = exports.font_wasm_convert(inputPointer, source.length, charset);
  if (!outputPointer) {
    fail(readCString(exports.memory, exports.font_wasm_error()) || 'Font conversion failed.');
  }
  const outputLength = exports.font_wasm_output_length();
  if (!outputLength || outputPointer + outputLength > exports.memory.buffer.byteLength) {
    fail('Font converter returned an invalid output buffer.');
  }
  const output = new Uint8Array(exports.memory.buffer, outputPointer, outputLength).slice();
  const family = readCString(exports.memory, exports.font_wasm_family());
  if (!family) fail('Font converter did not return a family name.');
  return { bytes: output, family };
}

function isFont(name: string): boolean {
  return /\.(ttf|otf)$/i.test(name);
}

function isLicense(name: string): boolean {
  const basename = name.slice(name.lastIndexOf('/') + 1);
  return /^(license|licence|copying|ofl)(\.|$)/i.test(basename);
}

function outputFontName(name: string, suffix: string): string {
  const dot = name.lastIndexOf('.');
  return `${name.slice(0, dot)}-${suffix}${name.slice(dot)}`;
}

async function run(request: FontConverterRequest): Promise<void> {
  if (!request.archive.byteLength) fail('The selected ZIP file is empty.');
  const archive = new Uint8Array(request.archive);
  const entries = inspectZip(archive);
  const fontEntries = entries.filter((entry) => !entry.directory && isFont(entry.name));
  const licenses = entries.filter((entry) => !entry.directory && isLicense(entry.name));
  if (!fontEntries.length) fail('ZIP must contain at least one .ttf or .otf font.');
  if (fontEntries.length > MAX_FONTS) fail(`ZIP may contain at most ${MAX_FONTS} font variants.`);
  if (!licenses.length) fail('ZIP must include one license file (for example OFL.txt or LICENSE.txt).');

  workerScope.postMessage({ type: 'progress', message: 'Checking and extracting ZIP contents…' });
  const files = extractZip(archive, entries);
  const licenseEntry = licenses[0];
  const license = files.get(licenseEntry.name);
  if (!license?.length) fail('The shared license file is empty or could not be read.');

  workerScope.postMessage({ type: 'progress', message: 'Loading the C/WebAssembly font converter…' });
  const wasmResponse = await fetch(request.wasmUrl);
  if (!wasmResponse.ok) fail(`Could not load the WebAssembly converter (${wasmResponse.status}).`);
  const wasmBytes = await wasmResponse.arrayBuffer();
  const wasmModule = await WebAssembly.compile(wasmBytes);
  const suffix = ['TCVN3', 'VNI', 'VIQR'][request.charset - 1];
  if (!suffix) fail('Choose a supported Vietnamese character set.');
  const familyNames = new Set<string>();
  const outputFiles: Record<string, Uint8Array> = Object.create(null);
  const outputPaths = new Set<string>();
  const addOutput = (name: string, content: Uint8Array) => {
    const normalized = name.toLocaleLowerCase('en-US');
    if (outputPaths.has(normalized)) {
      fail(`Output ZIP path collides with another entry: ${name}`);
    }
    outputPaths.add(normalized);
    outputFiles[name] = content;
  };

  for (let index = 0; index < fontEntries.length; ++index) {
    const entry = fontEntries[index];
    workerScope.postMessage({
      type: 'progress',
      message: `Converting font ${index + 1} of ${fontEntries.length}: ${entry.name}`,
    });
    const source = files.get(entry.name);
    if (!source?.length) fail(`Font file is empty or could not be read: ${entry.name}`);
    const converted = await convertFont(wasmModule, source, request.charset);
    familyNames.add(converted.family);
    if (familyNames.size > 1) {
      fail(`All fonts in one ZIP must belong to the same font family (found: ${[...familyNames].join(', ')}).`);
    }
    const destination = outputFontName(entry.name, suffix);
    addOutput(destination, converted.bytes);
  }

  for (const entry of entries) {
    if (entry.directory || isFont(entry.name) || isLicense(entry.name)) continue;
    const content = files.get(entry.name);
    if (content) addOutput(entry.name, content);
  }
  addOutput('LICENSE.txt', license);

  workerScope.postMessage({ type: 'progress', message: 'Creating the converted ZIP…' });
  const zipped = zipSync(outputFiles, { level: 6 });
  const result = zipped.buffer.slice(zipped.byteOffset, zipped.byteOffset + zipped.byteLength);
  workerScope.postMessage({
    type: 'result',
    archive: result,
    fontCount: fontEntries.length,
    family: [...familyNames][0],
  }, [result]);
}

workerScope.onmessage = (event) => {
  if (event.data.type !== 'convert') return;
  run(event.data).catch((error: unknown) => {
    workerScope.postMessage({
      type: 'error',
      message: error instanceof Error ? error.message : 'Font conversion failed.',
    });
  });
};
