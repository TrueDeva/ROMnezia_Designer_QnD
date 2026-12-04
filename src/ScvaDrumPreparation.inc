// Included only in the build-local SCCore decoder adaptation. Uses its
// verified descriptor, predictor, zone and fixed-point key-follow helpers.
// Mapping evidence: scva-native-drum-kit-records-v1; pitch/level/key split:
// NativeTS pitch_chain / drum_kit_table / note_renderer, attribution retained
// in docs/licenses/TabulaSonora-spec-BSD-3-Clause.txt. Audio parity unclaimed.
// TVA equations: TabulaSonora-spec ac212/scvx_engine.py, native C11 TVA
// decoder and separate rate/release rows. Copyright 2026 Kevin López Brante,
// BSD-3-Clause; see the retained license above. No image bytes are embedded.
Sc88DryTvaParameters scvaDrumTvaParameters(const Sc88DryAlphaPartial& partial,
    const Sc88DryAlphaNoteBinding& binding,const SccoreReferenceTables& tables,
    const uint8_t rateKey,const uint8_t velocity) noexcept {
  Sc88DryTvaParameters p;const auto& r=partial.sccoreParameters;
  const auto& t=tables.qndScva;
  const int level=partialLevel(partial,velocity,tables);
  p.qndScvaShape=t.tva->shape.data();
  if(level<=0) {p.levelGain=0;p.stageLevels.fill(0);return p;}
  int base=65535-tables.levelCurve[r[0x53]];
  const int k=int(int8_t(t.tva->levelKey[r[0x54]*128+60])),d=int(r[0x55])-64;
  if(k && d) {
    const int term=t.tva->velocityCurve[((std::abs(k)*t.scale[std::abs(d)]*2)>>8)&255]*256;
    base=std::clamp(base+((k<0)==(d<0)?term:-term),1,65535);
  }
  for(const auto attenuation:{tables.levelCurve[size_t(level)],
      tables.levelCurve[binding.zoneLevel],tables.levelCurve[partial.sccoreToneLevel]})
    base=std::max(1,base-int(attenuation));
  for(size_t i=0;i<4;++i) {
    const int target=base-tables.levelCurve[r[0x5a+i]];
    p.stageLevels[i]=target<=0?0.f:float(std::min(2.,2.*amplitudeOf(tables,target)));
  }
  auto rateScale=[&](int b,int m) {
    int u=m-64;if(!u)return 256;
    if(u<0) {b=(-int(int8_t(b)))&255;if(!b)b=255;u=-u;}
    b-=128;if(!b)return 256;
    const int v=(std::abs(b)*t.scale[u]*2)>>8;
    return t.rateOut[(128+(b<0?-v:v))&511];
  };
  auto levelScale=[&](int a,int b) {
    const int x=64-a,y=b-64;if(!x || !y)return 256;
    const int v=int(int16_t(std::abs(x)*t.scale[(std::abs(y)*2)&255]*4))>>8;
    return t.rateOut[(128+((x<0)!=(y<0)?-v:v))&511];
  };
  const int main=rateScale((t.tva->rateKey[r[0x65]*128+rateKey]-128)&255,r[0x67]);
  const int release=rateScale((t.tva->releaseKey[r[0x66]*128+rateKey]-128)&255,r[0x68]);
  for(size_t i=0;i<5;++i) {
    const uint8_t raw=r[0x5e+i];const int time=t.rates[raw&127];
    const auto scaled=std::min(int64_t(65535),(int64_t(i==4?release:main)*time)>>8);
    const auto ms=time<9?0:(int64_t(levelScale(level,r[i<2?0x69:0x6a]))*scaled)>>8;
    p.stageSeconds[i]=double(i==4 && ms<=10?4:ms)/1000.;
    p.stageExponential[i]=(raw&128)==0;
  }
  return p;
}
ScvaDrumPreparation prepareScvaDrums(const std::span<const std::byte> image) {
  ScvaDrumPreparation result;
  if(image.size()!=imageBytes) {result.error="Exact SCCore 1.1.6 required";return result;}
  result.interpolation=decodeSc88DryInterpolationKernel(image);
  if(!result.interpolation.valid()) {result.error="Invalid SCVA FIR table";return result;}
  result.tables.qndScva=qnd::ScvaFilterTables::readAccepted(image);
  for(size_t i=0;i<result.tables.levelCurve.size();++i)
    result.tables.levelCurve[i]=readU16(image,0x19a1a00+i*2);
  for(size_t i=0;i<256;++i) {
    result.tables.amplitudeHigh[i]=readU16(image,0x19a1ba0+i*2);
    result.tables.amplitudeLow[i]=readU16(image,0x19a1da0+i*2);
  }
  for(size_t i=0;i<result.tables.rateCurve.size();++i)
    result.tables.rateCurve[i]=readU16(image,0x19a1900+i*2);
  for(size_t i=0;i<result.tables.velocityCrossfade.size();++i)
    result.tables.velocityCrossfade[i]=byteAt(image,0x1a00020+i);
  std::unordered_map<uint16_t,uint16_t> tones,waves;
  const auto prepareTone=[&](uint16_t index)->uint16_t {
    if(index>=toneCount)return 0xffff;
    if(const auto found=tones.find(index);found!=tones.end())return found->second;
    Sc88DryAlphaPatch patch;
    const auto record=toneOffset+index*toneStride;
    bool audible=false;
    for(size_t slot=0;slot<2;++slot) {
      const auto at=record+0x24+slot*0x6e;
      const auto multi=readU16(image,at+2);
      if(multi==0xffff)continue;
      auto& partial=patch.partials[patch.partialCount++];
      partial.source=Sc88DryAlphaSource::sccoreReference;
      partial.sccoreToneLevel=byteAt(image,record+0xc);
      for(size_t i=0;i<0x6e;++i)partial.sccoreParameters[i]=byteAt(image,at+i);
      const auto& raw=partial.sccoreParameters;
      // The pinned manifest exports each TVA key-follow table as 128 rows x
      // 128 keys. Reject malformed/out-of-domain source records before they
      // can reach the native drum mapper's fixed-row lookup.
      if(raw[0x54]>=128U || raw[0x65]>=128U || raw[0x66]>=128U) {
        result.error="SCVA TVA key-follow row exceeds the pinned 128-row table";
        return 0xffff;
      }
      partial.forensics.rawTvfBaseCutoff=raw[0x2f];
      partial.forensics.rawTvfResonance=raw[0x30];partial.forensics.rawTvfType=raw[0x31];
      partial.forensics.rawPitchKeyFollow=static_cast<int16_t>(std::clamp((int(raw[0x13])-64)*16384/10,-32768,32767));
      // Native drum tone/zone/static TVA/TVF key is 60, independent of input key.
      const auto zoneKey=std::clamp(60+int(raw[0x10])-int(raw[4]),0,127);
      const auto waveNumber=waveFor(image,multi,zoneKey);
      if(!waveNumber) {result.error="Unresolved SCVA factory drum zone";return 0xffff;}
      auto [wave,inserted]=waves.try_emplace(*waveNumber,uint16_t(result.waves.size()));
      if(inserted) {
        auto prepared=prepareWave(image,descriptorAt(image,*waveNumber));
        if(!prepared) {result.error="Rejected SCVA factory drum wave";return 0xffff;}
        result.waves.push_back(std::move(*prepared));result.waveRecords.push_back(*waveNumber);
      }
      const auto descriptor=descriptorAt(image,*waveNumber);
      const auto nativeAttack=int(descriptor.rootKey)*1000+1024-int(descriptor.fineTune);
      const auto nativeSustain=nativeAttack-(int(descriptor.secondFineTune)-1024);
      for(int key=0;key<128;++key) {
        auto& binding=partial.notes[key];binding.waveIndex=wave->second;
        binding.zoneLevel=zoneLevelFor(image,multi,60,raw[4]);
        // Drum pitch has no melodic tuning-curve row. The kit plane supplies
        // the key; partial key-follow and transpose retain their native law.
        const auto follow=keyFollowFor(raw,key);
        const auto pitch=std::clamp(follow.key,0,127)*1000+follow.weight+(int(raw[0x11])-64)*10;
        binding.directInitialPitchRatio=std::exp2(double(pitch-nativeAttack)/12000.);
        binding.directSustainPitchRatio=std::exp2(double(pitch-nativeSustain)/12000.);
      }
      audible=true;
    }
    if(!audible) {result.error="Empty SCVA factory drum tone";return 0xffff;}
    const auto prepared=uint16_t(result.tones.size());
    tones.emplace(index,prepared);result.tones.push_back(std::move(patch));result.toneRecords.push_back(index);return prepared;
  };
  // Source LUT rows SC-8820, SC-88Pro, SC-88, SC-55; the later XG/GM2
  // namespaces are intentionally not admitted through a GS fallback.
  for(unsigned row=0;row<4;++row)for(unsigned pc=0;pc<128;++pc) {
    const auto lut=byteAt(image,0x19f1eb0+row*128+pc);
    if(lut==0xff)continue;
    const auto record=readU16(image,0x19f21b0+lut*2);
    if(record>=88) {result.error="Invalid SCVA factory selector";return result;}
    const auto base=0x18ad950+record*0x50c;
    ScvaDrumKit kit;kit.map=uint8_t(4-row);kit.program=uint8_t(pc);kit.record=uint8_t(record);
    for(unsigned i=0;i<12;++i)kit.name+=char(byteAt(image,base+0x500+i));
    while(!kit.name.empty() && kit.name.back()==' ')kit.name.pop_back();
    for(unsigned key=0;key<128;++key) {
      auto& k=kit.keys[key];const auto source=readU16(image,base+key*2);
      k.level=byteAt(image,base+0x100+key);k.pitch=byteAt(image,base+0x180+key);
      k.group=byteAt(image,base+0x200+key);k.pan=byteAt(image,base+0x280+key);
      k.reverb=byteAt(image,base+0x300+key);k.chorus=byteAt(image,base+0x380+key);
      k.delay=byteAt(image,base+0x400+key);k.receive=byteAt(image,base+0x480+key);
      k.sourceTone=source;
      if(source!=0xffff)k.tone=prepareTone(source);
      if(!result.error.empty())return result;
    }
    result.kits.push_back(std::move(kit));
  }
  if(result.kits.size()!=89)result.error="SCVA GS factory coverage changed";
  return result;
}
