# frozen_string_literal: true

# What the tasks share: where the documents are, and running sxml on them
# from the repository's root, where the interviews are.
module Anatomy
  ROOT = File.expand_path('..', __dir__)
  REPO = File.dirname(ROOT)
  SCHEMA = File.join(ROOT, 'schema/anatomy.xsd')

  module_function

  def relative(path) = path.delete_prefix("#{REPO}/")
  def sites = Dir[File.join(ROOT, 'sites/*.xml')].sort
  def interviews = Dir[File.join(REPO, 'interviews/*.xml')].sort
  def documents = [File.join(ROOT, 'vocabulary.xml'), File.join(ROOT, 'ideal.xml'), *sites]

  # The parameters lib.xsl reads: the root and the files under it.
  def params
    ["--param=root=#{REPO}/", "--param=sites=#{sites.map { relative(_1) }.join(' ')}",
     "--param=interviews=#{interviews.map { relative(_1) }.join(' ')}"]
  end

  def sxml(*arguments)
    system('sxml', *arguments, chdir: REPO) || exit(1)
  end
end
