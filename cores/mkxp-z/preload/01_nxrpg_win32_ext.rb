# frozen_string_literal: false
# cores/mkxp-z/preload/01_nxrpg_win32_ext.rb
#
# Loaded AFTER upstream `scripts/preload/win32_wrap.rb` when
# `manifest.coreOptions.mkxp.enableWin32ApiStubs == true`.
#
# Extends upstream `Win32API` (`User32` input/mouse/window stubs) with commonly
# used `Kernel32` INI helpers, `User32::GetSystemMetrics`, and `MessageBoxA/W`
# logging so Japanese/Chinese RGSS1/2/3 doujin games run without crashes.

module NxRpgWin32Ext
  module_function

  def wide_string(value)
    return '' unless value.is_a?(String)
    bytes = value.b
    ending = (0...bytes.bytesize / 2).find { |i| bytes.getbyte(i * 2) == 0 && bytes.getbyte(i * 2 + 1) == 0 }
    bytes = bytes.byteslice(0, ending * 2) if ending
    bytes.force_encoding('UTF-16LE').encode('UTF-8', invalid: :replace, undef: :replace)
  end

  def write_buffer(buffer, value, size, wide = false)
    return 0 unless buffer.is_a?(String) && size.to_i > 0
    size = size.to_i
    if wide
      encoded = value.encode('UTF-16LE', invalid: :replace, undef: :replace).b
      out = encoded.byteslice(0, [size - 1, 0].max * 2) || ''.b
      # Avoid returning a dangling UTF-16 surrogate.
      if out.bytesize >= 2 && (0xd800..0xdbff).cover?(out.byteslice(-2, 2).unpack1('v'))
        out = out.byteslice(0, out.bytesize - 2)
      end
      payload = out + "\0\0".b
      count = out.bytesize / 2
    else
      out = value.b.byteslice(0, [size - 1, 0].max) || ''.b
      payload = out + "\0".b
      count = out.bytesize
    end
    buffer[0, payload.bytesize] = payload
    count
  end

  def read_ini_value(file_path, section, key, default_val)
    target = defined?(NxRpgSaveRedirect) ? NxRpgSaveRedirect.redirect_for_read(file_path) : file_path
    return default_val unless File.exist?(target)

    cur_sec = nil
    sec_down = section.to_s.downcase
    key_down = key.to_s.downcase
    data = File.binread(target)
    data = if data.start_with?("\xFF\xFE".b)
             data.byteslice(2..).force_encoding('UTF-16LE').encode('UTF-8', invalid: :replace, undef: :replace)
           elsif data.start_with?("\xFE\xFF".b)
             data.byteslice(2..).force_encoding('UTF-16BE').encode('UTF-8', invalid: :replace, undef: :replace)
           else
             data.sub(/\A\xEF\xBB\xBF/n, '').force_encoding('UTF-8').scrub('')
           end
    data.each_line do |raw_line|
      line = raw_line.strip
      next if line.empty? || line.start_with?(';', '#')

      if line.start_with?('[') && line.end_with?(']')
        cur_sec = line[1..-2].strip.downcase
        next
      end
      next unless cur_sec == sec_down

      eq = line.index('=')
      next unless eq

      k = line[0...eq].strip.downcase
      return line[(eq + 1)..].strip if k == key_down
    end
    default_val
  rescue StandardError
    default_val
  end

  def write_ini_value(file_path, section, key, value)
    return 0 unless defined?(NxRpgSaveRedirect) && NxRpgSaveRedirect.save_dir
    rel = NxRpgSaveRedirect.normalize_rel(file_path)
    return 0 unless rel && NxRpgSaveRedirect.save_relative_path?(rel)
    return 0 if rel.split('/').any? { |part| part == '..' }
    source = NxRpgSaveRedirect.redirect_for_read(file_path)
    target = NxRpgSaveRedirect.redirect_for_write(file_path)
    encoding = nil
    lines = if File.exist?(source)
              raw = File.binread(source)
              if raw.start_with?("\xFF\xFE".b) || raw.start_with?("\xFE\xFF".b)
                encoding = raw.start_with?("\xFF\xFE".b) ? 'UTF-16LE' : 'UTF-16BE'
                raw = raw.byteslice(2..).force_encoding(encoding).encode('UTF-8', invalid: :replace, undef: :replace)
              else
                raw = raw.force_encoding('UTF-8').scrub('')
              end
              raw.lines.map(&:chomp)
            else
              []
            end

    sec_header = "[#{section}]"
    sec_down = section.to_s.downcase
    key_down = key.to_s.downcase
    in_sec = false
    sec_end_idx = nil
    updated = false

    lines.each_with_index do |line, idx|
      stripped = line.strip
      if stripped.start_with?('[') && stripped.end_with?(']')
        if in_sec && !updated
          sec_end_idx = idx
          break
        end
        in_sec = (stripped[1..-2].strip.downcase == sec_down)
      elsif in_sec
        eq = stripped.index('=')
        if eq && stripped[0...eq].strip.downcase == key_down
          lines[idx] = "#{key}=#{value}"
          updated = true
          break
        end
      end
    end

    unless updated
      if in_sec
        insert_at = sec_end_idx || lines.length
        lines.insert(insert_at, "#{key}=#{value}")
      else
        lines << sec_header
        lines << "#{key}=#{value}"
      end
    end

    payload = lines.join("\r\n") + "\r\n"
    if encoding
      bom = encoding == 'UTF-16LE' ? "\xFF\xFE".b : "\xFE\xFF".b
      payload = bom + payload.encode(encoding).b
    end
    if defined?(NxRpgSaveRedirect)
      NxRpgSaveRedirect.ensure_dir(File.dirname(target))
      tmp = "#{target}.tmp"
      File.open(tmp, 'wb') do |file|
        file.write(payload)
        file.flush
        begin
          file.fsync
        rescue NotImplementedError, Errno::EINVAL
          nil
        end
      end
      File.rename(tmp, target)
    else
      File.binwrite(target, payload)
    end
    1
  rescue StandardError
    0
  end
end

if defined?(Win32API)
  class Win32API
    # Ruby constructors are private, including the upstream Win32 wrapper.
    if private_method_defined?(:initialize) && !private_method_defined?(:nxrpg_orig_initialize)
      alias nxrpg_orig_initialize initialize
    end
    if method_defined?(:call) && !method_defined?(:nxrpg_orig_call)
      alias nxrpg_orig_call call
    end

    def initialize(dll, func, import = 'V', export = 'V', calltype = :stdcall)
      @nxrpg_dll = dll.to_s.downcase.sub(/\.dll\z/, '')
      @nxrpg_func = func.to_s
      if respond_to?(:nxrpg_orig_initialize, true)
        nxrpg_orig_initialize(dll.to_s.dup, func.to_s.dup, import, export, calltype)
      end
    end

    def call(*args)
      case [@nxrpg_dll, @nxrpg_func]
      when ['kernel32', 'GetPrivateProfileStringA'], ['kernel32', 'GetPrivateProfileString']
        sec, key, default_val, buf, buf_size, filename = args
        val = NxRpgWin32Ext.read_ini_value(filename.to_s, sec.to_s, key.to_s, default_val.to_s)
        return NxRpgWin32Ext.write_buffer(buf, val, buf_size)
      when ['kernel32', 'GetPrivateProfileStringW']
        sec, key, default_val, buf, buf_size, filename = args
        decode = NxRpgWin32Ext.method(:wide_string)
        val = NxRpgWin32Ext.read_ini_value(decode.call(filename), decode.call(sec), decode.call(key), decode.call(default_val))
        return NxRpgWin32Ext.write_buffer(buf, val, buf_size, true)
      when ['kernel32', 'GetPrivateProfileIntW']
        sec, key, default_int, filename = args
        decode = NxRpgWin32Ext.method(:wide_string)
        return NxRpgWin32Ext.read_ini_value(decode.call(filename), decode.call(sec), decode.call(key), default_int.to_s).to_i
      when ['kernel32', 'WritePrivateProfileStringW']
        sec, key, val, filename = args
        return 0 unless sec.is_a?(String) && key.is_a?(String) && val.is_a?(String)
        decode = NxRpgWin32Ext.method(:wide_string)
        return NxRpgWin32Ext.write_ini_value(decode.call(filename), decode.call(sec), decode.call(key), decode.call(val))
      when ['kernel32', 'GetPrivateProfileIntA'], ['kernel32', 'GetPrivateProfileInt']
        sec, key, default_int, filename = args
        val = NxRpgWin32Ext.read_ini_value(filename.to_s, sec.to_s, key.to_s, default_int.to_s)
        return val.to_i
      when ['kernel32', 'WritePrivateProfileStringA'], ['kernel32', 'WritePrivateProfileString']
        sec, key, val, filename = args
        return 0 unless sec.is_a?(String) && key.is_a?(String) && val.is_a?(String)
        return NxRpgWin32Ext.write_ini_value(filename.to_s, sec.to_s, key.to_s, val.to_s)
      when ['kernel32', 'GetFileAttributesA'], ['kernel32', 'GetFileAttributes'], ['kernel32', 'GetFileAttributesW']
        path = @nxrpg_func.end_with?('W') ? NxRpgWin32Ext.wide_string(args[0]) : args[0].to_s.split("\0", 2)[0]
        path = NxRpgSaveRedirect.redirect_for_read(path) if defined?(NxRpgSaveRedirect)
        begin
          stat = File.stat(path)
          return stat.directory? ? 0x10 : 0x80
        rescue SystemCallError, ArgumentError
          return 0xffff_ffff
        end
      when ['kernel32', 'GetLocalTime'], ['kernel32', 'GetSystemTime']
        time = @nxrpg_func == 'GetSystemTime' ? Time.now.utc : Time.now
        fields = [time.year, time.month, time.wday, time.day, time.hour, time.min, time.sec, time.usec / 1000]
        args[0][0, 16] = fields.pack('v8') if args[0].is_a?(String)
        return 0
      when ['kernel32', 'GetTickCount'], ['winmm', 'timeGetTime']
        ticks = if defined?(Process::CLOCK_MONOTONIC)
                  Process.clock_gettime(Process::CLOCK_MONOTONIC, :millisecond)
                else
                  (Time.now.to_f * 1000).to_i
                end
        return ticks & 0xffff_ffff
      when ['user32', 'GetSystemMetrics']
        idx = args[0].to_i
        return 1280 if idx == 0 # SM_CXSCREEN
        return 720 if idx == 1  # SM_CYSCREEN
        return 0
      when ['user32', 'MessageBoxA'], ['user32', 'MessageBoxW']
        return 1 # IDOK
      end

      return nxrpg_orig_call(*args) if respond_to?(:nxrpg_orig_call, true)
      0
    end
  end
end
