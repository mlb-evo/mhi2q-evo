import Foundation
import VideoToolbox
final class Fixture {
    let lock = NSLock()
    var data = Data([65,80,86,49,0,0,0,0])
    var config = false, frames = 0, failures = 0
    func record(_ op: UInt8, _ bytes: Data) {
        let n=bytes.count
        data.append(contentsOf:[op,0,0,0,UInt8(n&255),UInt8((n>>8)&255),UInt8((n>>16)&255),UInt8((n>>24)&255)])
        data.append(bytes)
    }
    func receive(_ err: OSStatus, _ sample: CMSampleBuffer?) {
        lock.lock(); defer { lock.unlock() }
        guard err == 0, let sample=sample else { failures += 1; return }
        if !config {
            guard let format=CMSampleBufferGetFormatDescription(sample),
                  let atoms=CMFormatDescriptionGetExtension(format,extensionKey:kCMFormatDescriptionExtension_SampleDescriptionExtensionAtoms) as? [String:Any],
                  let avcc=atoms["avcC"] as? Data else { failures += 1; return }
            record(1,avcc); config=true
        }
        guard let block=CMSampleBufferGetDataBuffer(sample) else { failures += 1; return }
        var bytes=Data(count:CMBlockBufferGetDataLength(block))
        let n=bytes.count
        let error=bytes.withUnsafeMutableBytes { p in CMBlockBufferCopyDataBytes(block,atOffset:0,dataLength:n,destination:p.baseAddress!) }
        if error != 0 { failures += 1; return }
        record(0,bytes); frames += 1
    }
}
let fixture=Fixture()
var session: VTCompressionSession?
let error=VTCompressionSessionCreate(allocator:kCFAllocatorDefault,width:64,height:48,codecType:kCMVideoCodecType_H264,
    encoderSpecification:nil,imageBufferAttributes:nil,compressedDataAllocator:nil,outputCallback:{ ref,_,err,_,sample in
        Unmanaged<Fixture>.fromOpaque(ref!).takeUnretainedValue().receive(err,sample)
    },refcon:Unmanaged.passUnretained(fixture).toOpaque(),compressionSessionOut:&session)
precondition(error == 0 && session != nil,"encoder create \(error)")
VTSessionSetProperty(session!,key:kVTCompressionPropertyKey_AllowFrameReordering,value:kCFBooleanFalse)
precondition(VTCompressionSessionPrepareToEncodeFrames(session!) == 0)
for i in 0..<5 {
    var pixel: CVPixelBuffer?
    precondition(CVPixelBufferCreate(kCFAllocatorDefault,64,48,kCVPixelFormatType_32BGRA,nil,&pixel) == 0)
    CVPixelBufferLockBaseAddress(pixel!,[])
    let base=CVPixelBufferGetBaseAddress(pixel!)!.assumingMemoryBound(to:UInt8.self)
    let stride=CVPixelBufferGetBytesPerRow(pixel!)
    for y in 0..<48 { for x in 0..<64 {
        let p=base+y*stride+x*4; p[0]=UInt8(30+i*10); p[1]=90; p[2]=180; p[3]=255
    } }
    CVPixelBufferUnlockBaseAddress(pixel!,[])
    precondition(VTCompressionSessionEncodeFrame(session!,imageBuffer:pixel!,presentationTimeStamp:CMTime(value:Int64(i),timescale:30),
        duration:CMTime(value:1,timescale:30),frameProperties:nil,sourceFrameRefcon:nil,infoFlagsOut:nil) == 0)
}
precondition(VTCompressionSessionCompleteFrames(session!,untilPresentationTimeStamp:.invalid) == 0)
VTCompressionSessionInvalidate(session!)
precondition(fixture.frames == 5 && fixture.failures == 0)
try fixture.data.write(to:URL(fileURLWithPath:CommandLine.arguments[1]),options:.withoutOverwriting)
print("APV1 fixture: \(fixture.frames) encoded H.264 frames")
