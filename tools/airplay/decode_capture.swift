// Offline decoder for the bounded APV1 capture. Uses macOS frameworks only.
import Foundation
import VideoToolbox
import CoreImage
import ImageIO

enum CaptureError: Error { case invalid(String) }
func check(_ ok: Bool, _ message: String) throws {
    if !ok { throw CaptureError.invalid(message) }
}
func status(_ value: OSStatus, _ operation: String) throws {
    try check(value == noErr, "\(operation): OSStatus \(value)")
}
func be(_ bytes: [UInt8], _ offset: Int, _ count: Int) -> Int {
    var result = 0
    for i in 0..<count { result = result << 8 | Int(bytes[offset+i]) }
    return result
}
func formatFor(_ data: Data) throws -> CMVideoFormatDescription {
    var bytes = [UInt8](data)
    var hevc = false
    if bytes.count >= 8 {
        let kind = String(bytes: bytes[4..<8], encoding: .ascii)
        if kind == "avcC" || kind == "hvcC" {
            try check(be(bytes,0,4) == bytes.count, "Invalid codec box length")
            hevc = kind == "hvcC"; bytes.removeFirst(8)
        }
    }
    var sets: [NSData] = []
    var lengthSize = 0
    var offset = 0
    func readSets(_ count: Int) throws {
        for _ in 0..<count {
            try check(offset+2 <= bytes.count, "Truncated parameter-set length")
            let size = be(bytes,offset,2); offset += 2
            try check(size > 0 && size <= bytes.count-offset, "Truncated parameter set")
            sets.append(Data(bytes[offset..<offset+size]) as NSData); offset += size
        }
    }
    if hevc {
        try check(bytes.count >= 23 && bytes[0] == 1, "Invalid HEVC config")
        lengthSize = Int(bytes[21]&3)+1; offset = 23
        for _ in 0..<Int(bytes[22]) {
            try check(offset+3 <= bytes.count, "Truncated HEVC array")
            let count = be(bytes,offset+1,2); offset += 3; try readSets(count)
        }
    } else {
        try check(bytes.count >= 7 && bytes[0] == 1, "Unsupported AVC configuration")
        lengthSize = Int(bytes[4]&3)+1; offset = 6
        try readSets(Int(bytes[5]&31))
        try check(offset < bytes.count, "Missing PPS")
        let count = Int(bytes[offset]); offset += 1; try readSets(count)
    }
    try check(!sets.isEmpty && [1,2,4].contains(lengthSize), "Invalid parameter sets/NAL lengths")
    let pointers = sets.map { $0.bytes.assumingMemoryBound(to: UInt8.self) }
    let sizes = sets.map { $0.length }
    var format: CMFormatDescription?
    let err = pointers.withUnsafeBufferPointer { p in sizes.withUnsafeBufferPointer { n in
        if hevc {
            return CMVideoFormatDescriptionCreateFromHEVCParameterSets(allocator: kCFAllocatorDefault,
                parameterSetCount: sets.count, parameterSetPointers: p.baseAddress!, parameterSetSizes: n.baseAddress!,
                nalUnitHeaderLength: Int32(lengthSize), extensions: nil, formatDescriptionOut: &format)
        }
        return CMVideoFormatDescriptionCreateFromH264ParameterSets(allocator: kCFAllocatorDefault,
            parameterSetCount: sets.count, parameterSetPointers: p.baseAddress!, parameterSetSizes: n.baseAddress!,
            nalUnitHeaderLength: Int32(lengthSize), formatDescriptionOut: &format)
    } }
    try status(err, "Create codec format"); try check(format != nil, "No codec format")
    return format!
}
final class Output {
    let lock = NSLock()
    let path: URL
    var frames = 0, failures = 0
    var saved = false
    var latest: CVImageBuffer?
    init(_ path: URL) { self.path = path }
    func receive(_ err: OSStatus, _ image: CVImageBuffer?) {
        lock.lock(); defer { lock.unlock() }
        guard err == noErr, let image = image else { failures += 1; return }
        frames += 1
        latest = image
        if saved { return }
        let ci = CIImage(cvPixelBuffer: image)
        guard let cg = CIContext().createCGImage(ci, from: ci.extent),
              let dest = CGImageDestinationCreateWithURL(path as CFURL, "public.png" as CFString, 1, nil) else {
            failures += 1; return
        }
        CGImageDestinationAddImage(dest,cg,nil)
        saved = CGImageDestinationFinalize(dest)
        if !saved { failures += 1 }
        else { print("First decoded frame: \(cg.width)x\(cg.height), \(path.path)") }
    }
}
func saveLast(_ sink: Output, _ path: URL) throws {
    guard let image = sink.latest else { throw CaptureError.invalid("No final frame") }
    let ci = CIImage(cvPixelBuffer:image)
    guard let cg = CIContext().createCGImage(ci,from:ci.extent),
          let dest = CGImageDestinationCreateWithURL(path as CFURL,"public.png" as CFString,1,nil) else {
        throw CaptureError.invalid("Cannot save final frame")
    }
    CGImageDestinationAddImage(dest,cg,nil)
    try check(CGImageDestinationFinalize(dest),"Cannot write final PNG")
    print("Last decoded frame: \(path.path)")
}
func run() throws {
    try check(CommandLine.arguments.count == 3, "Usage: decode_capture INPUT.apv OUTPUT.png")
    let input = URL(fileURLWithPath: CommandLine.arguments[1])
    let output = URL(fileURLWithPath: CommandLine.arguments[2])
    let lastOutput = output.deletingPathExtension().appendingPathExtension("last.png")
    try check(!FileManager.default.fileExists(atPath: output.path) && !FileManager.default.fileExists(atPath:lastOutput.path), "Output already exists")
    let attrs = try FileManager.default.attributesOfItem(atPath: input.path)
    try check((attrs[.size] as? NSNumber)?.intValue ?? Int.max <= 8*1024*1024, "Capture exceeds 8 MiB")
    let data = try Data(contentsOf: input)
    try check(data.count >= 8 && Array(data.prefix(8)) == [65,80,86,49,0,0,0,0], "Invalid APV1 header")
    let sink = Output(output)
    var session: VTDecompressionSession?
    var format: CMFormatDescription?
    func finish() {
        if let s = session {
            VTDecompressionSessionFinishDelayedFrames(s)
            VTDecompressionSessionWaitForAsynchronousFrames(s)
            VTDecompressionSessionInvalidate(s)
        }
        session = nil
    }
    defer { finish() }
    var offset = 8, submitted = 0
    while offset < data.count {
        try check(data.count-offset >= 8, "Truncated record header; retrieve after capture-closed")
        let opcode = data[offset]
        try check(data[offset+1] == 0 && data[offset+2] == 0 && data[offset+3] == 0, "Invalid record flags")
        let size = Int(data[offset+4]) | Int(data[offset+5])<<8 | Int(data[offset+6])<<16 | Int(data[offset+7])<<24
        offset += 8
        try check(size <= data.count-offset, "Truncated record body; retrieve after capture-closed")
        let body = data.subdata(in: offset..<offset+size); offset += size
        if opcode == 1 {
            finish(); format = try formatFor(body)
            let dims = CMVideoFormatDescriptionGetDimensions(format!)
            print("Codec configuration accepted: \(dims.width)x\(dims.height), \(body.count) bytes")
            var callback = VTDecompressionOutputCallbackRecord(decompressionOutputCallback: { ref, _, err, _, image, _, _ in
                guard let ref = ref else { return }
                Unmanaged<Output>.fromOpaque(ref).takeUnretainedValue().receive(err,image)
            }, decompressionOutputRefCon: Unmanaged.passUnretained(sink).toOpaque())
            try status(VTDecompressionSessionCreate(allocator: kCFAllocatorDefault, formatDescription: format!,
                decoderSpecification: nil, imageBufferAttributes: nil, outputCallback: &callback,
                decompressionSessionOut: &session), "Create decoder")
        } else if opcode == 0 {
            try check(session != nil && format != nil && size > 0, "Video before valid configuration")
            var block: CMBlockBuffer?
            try status(CMBlockBufferCreateWithMemoryBlock(allocator: kCFAllocatorDefault, memoryBlock: nil,
                blockLength: size, blockAllocator: kCFAllocatorDefault, customBlockSource: nil, offsetToData: 0,
                dataLength: size, flags: 0, blockBufferOut: &block), "Allocate video buffer")
            try body.withUnsafeBytes { p in
                try status(CMBlockBufferReplaceDataBytes(with: p.baseAddress!, blockBuffer: block!, offsetIntoDestination: 0,
                    dataLength: size), "Copy video buffer")
            }
            var sample: CMSampleBuffer?
            var count = size
            var timing = CMSampleTimingInfo(duration: CMTime(value:1,timescale:30),
                presentationTimeStamp: CMTime(value:Int64(submitted),timescale:30), decodeTimeStamp: .invalid)
            try status(CMSampleBufferCreateReady(allocator: kCFAllocatorDefault, dataBuffer: block,
                formatDescription: format, sampleCount: 1, sampleTimingEntryCount: 1, sampleTimingArray: &timing,
                sampleSizeEntryCount: 1, sampleSizeArray: &count, sampleBufferOut: &sample), "Create video sample")
            try status(VTDecompressionSessionDecodeFrame(session!, sampleBuffer: sample!, flags: [],
                frameRefcon: nil, infoFlagsOut: nil), "Decode frame")
            submitted += 1
        } else if opcode == 2 {
            throw CaptureError.invalid("HU rejected a video frame; \(size)-byte diagnostic sample retained in APV1, not submitted to decoder")
        } else { throw CaptureError.invalid("Unknown capture opcode \(opcode)") }
    }
    finish()
    print("Submitted=\(submitted) decoded=\(sink.frames) errors=\(sink.failures)")
    try check(submitted > 0, "Capture contains configuration only; HU did not save any video frames")
    try check(sink.saved && sink.frames > 0 && sink.failures == 0, "No complete successful decode")
    try saveLast(sink,lastOutput)
}
do { try run() } catch { fputs("\(error)\n", stderr); exit(1) }
