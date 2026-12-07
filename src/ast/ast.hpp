#pragma once

#include "utils/defs.hpp"
#include "lexer/token.hpp"
#include "resolver/resolver.hpp"
#include "resolver/exception.hpp"
#include "bytecode/compile/emit.hpp"
#include "bytecode/exception.hpp"

#include "utils/fmt.hpp"

#include <memory>
#include <vector>
#include <utility>
#include <optional>

namespace bloop::ast {
	using TResolver = bloop::resolver::internal::Resolver;
	using TBCBuilder = bloop::bytecode::CByteCodeBuilder;
	using TOpCode = bloop::bytecode::EOpCode;

	// the kinds of nodes that other code needs to tell apart: the As* accessors below return them (no RTTI)
	struct BinaryExpression;
	struct Unary;
	struct FunctionCall;
	struct Subscript;
	struct PropertyAccess;
	struct FunctionDeclarationStatement;
	struct ImportStatement;
	struct ExpressionStatement;
	struct VariableDeclaration;

	struct AbstractSyntaxTree	{
		AbstractSyntaxTree(bloop::CodePosition cp) : m_oApproximatePosition(cp){}
		virtual ~AbstractSyntaxTree() = default;
		bloop::CodePosition m_oApproximatePosition;

		inline void Emit(TBCBuilder& builder, TOpCode insn) const {
			builder.Emit(insn, { m_oApproximatePosition });
		}
		inline void Emit(TBCBuilder& builder, TOpCode insn, bloop::BloopIndex arg) const {
			builder.Emit(insn, arg, { m_oApproximatePosition });
		}
		inline void Emit(TBCBuilder& builder, TOpCode insn, bloop::BloopIndex arg, bloop::BloopIndex arg2) const {
			builder.Emit(insn, arg, arg2, { m_oApproximatePosition });
		}
		inline void Emit(TBCBuilder& builder, TOpCode insn, bloop::BloopIndex arg, bloop::BloopIndex arg2, bloop::BloopIndex arg3) const {
			builder.Emit(insn, arg, arg2, arg3, { m_oApproximatePosition });
		}
		[[nodiscard]] inline bloop::BloopOffset EmitJump(TBCBuilder& builder, TOpCode opcode) {
			return builder.EmitJump(opcode, {m_oApproximatePosition});
		}
		inline void EmitJump(TBCBuilder& builder, TOpCode opcode, bloop::BloopOffset target) {
			builder.EmitJump(opcode, target, { m_oApproximatePosition });

		}
		inline void PatchJump(TBCBuilder& builder, bloop::BloopOffset src, bloop::BloopOffset dst) {
			builder.PatchJump(src, dst);
		}

	};

	struct Statement : AbstractSyntaxTree {
		Statement(bloop::CodePosition cp) : AbstractSyntaxTree(cp){}
		virtual void Resolve(TResolver& resolver) = 0;
		virtual void EmitByteCode(TBCBuilder& builder) = 0;
		[[nodiscard]] virtual constexpr bool IsFunction() const noexcept { return false; }
		[[nodiscard]] virtual constexpr bool IsReturn() const noexcept { return false; }
		[[nodiscard]] virtual constexpr bool IsDeclaration() const noexcept { return false; }

		// the name this statement declares in its scope (let, const, fn), if any
		[[nodiscard]] virtual const bloop::BloopString* GetDeclaredName() const noexcept { return nullptr; }

		// this statement as that kind, or null
		[[nodiscard]] virtual FunctionDeclarationStatement* AsFunction() noexcept { return nullptr; }
		[[nodiscard]] virtual ImportStatement* AsImport() noexcept { return nullptr; }
		[[nodiscard]] virtual ExpressionStatement* AsExpressionStatement() noexcept { return nullptr; } // (return and throw too)
		[[nodiscard]] virtual VariableDeclaration* AsVariableDeclaration() noexcept { return nullptr; }

		// "export" in front of a global declaration
		bloop::BloopBool m_bExported{};
	};

	struct BlockStatement : Statement {
		BlockStatement(const bloop::CodePosition& cp) : Statement(cp){}


		virtual void Resolve(TResolver& resolver) override {
			resolver.BeginScope();
			ResolveStatements(resolver);
			resolver.EndScope();
		}

		void ResolveNoScopeManagement(TResolver& resolver) {
			ResolveStatements(resolver);
		}

		virtual void EmitByteCode(TBCBuilder& builder) override {
			std::ranges::for_each(m_oStatements, [&builder](const auto& s) { s->EmitByteCode(builder); });
		}

		void AddStatement(std::unique_ptr<Statement>&& stmt) {
			m_oStatements.emplace_back(std::forward<decltype(stmt)>(stmt));
		}
		
		std::vector<std::unique_ptr<Statement>> m_oStatements;

	private:
		void ResolveStatements(TResolver& resolver);
	};
	struct UnnamedScopeStatement : BlockStatement {
		UnnamedScopeStatement(const bloop::CodePosition& cp) : BlockStatement(cp) {}
	};

	struct IdentifierExpression;
	struct Expression : AbstractSyntaxTree {
		Expression(const bloop::CodePosition& cp) : AbstractSyntaxTree(cp) {}

		virtual void Resolve(TResolver& resolver) = 0;
		virtual void EmitByteCode(TBCBuilder& builder, bool want_value) = 0;
		[[nodiscard]] virtual constexpr bool IsConst() const noexcept { return false; }

		[[nodiscard]] virtual IdentifierExpression* GetIdentifier() noexcept { return nullptr; }

		// this expression as that kind, or null
		[[nodiscard]] virtual BinaryExpression* AsBinary() noexcept { return nullptr; } // (all of the ones below are)
		[[nodiscard]] virtual Unary* AsUnary() noexcept { return nullptr; }            // a prefix or a postfix
		[[nodiscard]] virtual FunctionCall* AsFunctionCall() noexcept { return nullptr; }
		[[nodiscard]] virtual Subscript* AsSubscript() noexcept { return nullptr; }
		[[nodiscard]] virtual PropertyAccess* AsPropertyAccess() noexcept { return nullptr; }
		// only a plain name (unlike GetIdentifier, which also finds the one inside -x or x++)
		[[nodiscard]] virtual IdentifierExpression* AsIdentifier() noexcept { return nullptr; }

	};

	// (null stays null, like a dynamic_cast)
	[[nodiscard]] inline BinaryExpression* AsBinary(Expression* expression) noexcept { return expression ? expression->AsBinary() : nullptr; }

	struct ExpressionStatement : Statement {
		ExpressionStatement(std::unique_ptr<Expression>&& expr, CodePosition cp) 
			: Statement(cp), m_pExpression(std::forward<decltype(expr)>(expr)){}

		[[nodiscard]] ExpressionStatement* AsExpressionStatement() noexcept override { return this; }

		void Resolve(TResolver& resolver) override {
			return m_pExpression->Resolve(resolver);
		}
		virtual void EmitByteCode(TBCBuilder& builder) override {
			return m_pExpression->EmitByteCode(builder, false);
		}

		std::unique_ptr<Expression> m_pExpression;
	};

	struct Program : BlockStatement {
		Program(const bloop::CodePosition& cp) : BlockStatement(cp) {}

		bloop::BloopIndex m_uNumFunctions{};
		bloop::BloopIndex m_uNumGlobals{}; //includes functions

		//used by the bytecode generator
		std::vector<bloop::ast::FunctionDeclarationStatement*> m_oAllFunctions;
		std::vector<bloop::ast::FunctionDeclarationStatement*> m_oTopLevelFunctions;
	};

	struct LiteralExpression : Expression {
		LiteralExpression(const bloop::CodePosition& cp) : Expression(cp) {}
		[[nodiscard]] constexpr bool IsConst() const noexcept override { return true; }

		void Resolve([[maybe_unused]]TResolver& resolver) override {
			return; // do nothing
		}
		void EmitByteCode(TBCBuilder& builder, bool want_value) override {
			const auto idx = builder.AddConstant(m_oConstant);
			Emit(builder, TOpCode::LOAD_CONST, idx);

			if (!want_value)
				Emit(builder, TOpCode::POP);
		};

		bloop::ConstantData m_oConstant;
	};

	struct IdentifierExpression : Expression {
		IdentifierExpression(const bloop::CodePosition& cp) : Expression(cp) {}
		[[nodiscard]] IdentifierExpression* GetIdentifier() noexcept override { return this; }
		[[nodiscard]] IdentifierExpression* AsIdentifier() noexcept override { return this; }
		using ResolvedIdentifier = bloop::resolver::internal::ResolvedIdentifier;
		void Resolve(TResolver& resolver) override {
			m_oResolver = resolver.ResolveIdentifier(m_sName);

			if(m_oResolver.m_eKind == ResolvedIdentifier::Kind::Error)
				throw bloop::exception::ResolverError(BLOOPTEXT("unknown identifier: ") + m_sName, m_oApproximatePosition);

			m_bIsConst = m_oResolver.m_bConst;
		}
		void Store(TBCBuilder& builder, bool want_value) {
			switch (m_oResolver.m_eKind) {
			case ResolvedIdentifier::Kind::Local:
				Emit(builder, TOpCode::STORE_LOCAL, m_oResolver.m_uSlot);
				Emit(builder, TOpCode::LOAD_LOCAL, m_oResolver.m_uSlot);
				break;
			case ResolvedIdentifier::Kind::Upvalue:
				Emit(builder, TOpCode::STORE_UPVALUE, m_oResolver.m_uSlot);
				Emit(builder, TOpCode::LOAD_UPVALUE, m_oResolver.m_uSlot);
				break;
			case ResolvedIdentifier::Kind::Global:
				Emit(builder, TOpCode::STORE_GLOBAL, m_oResolver.m_uSlot);
				Emit(builder, TOpCode::LOAD_GLOBAL, m_oResolver.m_uSlot);
				break;
			default:
				throw bloop::exception::ResolverError(BLOOPTEXT("error case in: ") + m_sName, m_oApproximatePosition);
			}

			if (!want_value)
				Emit(builder, TOpCode::POP);
		}
		void EmitByteCode(TBCBuilder& builder, bool want_value) override {
			switch (m_oResolver.m_eKind) {
			case ResolvedIdentifier::Kind::Local:
				Emit(builder, TOpCode::LOAD_LOCAL, m_oResolver.m_uSlot);
				break;
			case ResolvedIdentifier::Kind::Upvalue:
				Emit(builder, TOpCode::LOAD_UPVALUE, m_oResolver.m_uSlot);
				break;
			case ResolvedIdentifier::Kind::Global:
				Emit(builder, TOpCode::LOAD_GLOBAL, m_oResolver.m_uSlot);
				break;
			default:
				throw bloop::exception::ResolverError(BLOOPTEXT("error case in: ") + m_sName, m_oApproximatePosition);
			}

			if (!want_value)
				Emit(builder, TOpCode::POP);
		}
		[[nodiscard]] constexpr bool IsConst() const noexcept override { return m_bIsConst; }

		bloop::BloopString m_sName;
		bloop::BloopBool m_bIsConst{};
		bloop::resolver::internal::ResolvedIdentifier m_oResolver{};
	};

	struct BinaryExpression : Expression {
		BinaryExpression(const bloop::CodePosition& cp) : Expression(cp) {}
		BinaryExpression(bloop::EPunctuation punc, const bloop::CodePosition& cp) : Expression(cp), m_ePunctuation(punc){}

		[[nodiscard]] BinaryExpression* AsBinary() noexcept override { return this; }

		virtual void Resolve(TResolver& resolver) override {
			left->Resolve(resolver);
			right->Resolve(resolver);
		}

		virtual void EmitByteCode(TBCBuilder& builder, bool want_value) override {
			if (m_ePunctuation == bloop::EPunctuation::p_logical_and || m_ePunctuation == bloop::EPunctuation::p_logical_or) {
				EmitShortCircuit(builder, want_value);
				return;
			}

			left->EmitByteCode(builder, true);
			right->EmitByteCode(builder, true);

			if (!bloop::bytecode::conversionTable.contains(m_ePunctuation))
				throw bloop::exception::ByteCodeError(BLOOPTEXT("unsupported operation"), m_oApproximatePosition);

			Emit(builder, bloop::bytecode::conversionTable.at(m_ePunctuation));

			if (!want_value)
				Emit(builder, TOpCode::POP);
		}

		// a && b, a || b: b only runs when a doesn't decide the result (the guard in `x !== undefined && x.y`).
		// The result is a boolean (whether the operand that decided it is truthy)
		//   a && b:  a, JZ false;  b, !!;  JMP end;  false: false
		//   a || b:  a, JZ right;  true;   JMP end;  right: b, !!
		void EmitShortCircuit(TBCBuilder& builder, bool want_value) {
			const bool isAnd = m_ePunctuation == bloop::EPunctuation::p_logical_and;
			const auto boolean = [&](bool value) {
				Emit(builder, TOpCode::LOAD_CONST, builder.AddConstant({ bloop::BloopString(1, value ? '\x01' : '\x00'), bloop::EValueType::t_boolean }));
			};
			const auto rightAsBoolean = [&]() {
				right->EmitByteCode(builder, true);
				Emit(builder, TOpCode::NOT);
				Emit(builder, TOpCode::NOT);
			};

			left->EmitByteCode(builder, true);
			const auto whenFalsy = EmitJump(builder, TOpCode::JZ);

			if (isAnd)
				rightAsBoolean();
			else
				boolean(true);
			const auto toEnd = EmitJump(builder, TOpCode::JMP);

			PatchJump(builder, whenFalsy, builder.m_uOffset);
			if (isAnd)
				boolean(false);
			else
				rightAsBoolean();

			PatchJump(builder, toEnd, builder.m_uOffset);

			if (!want_value)
				Emit(builder, TOpCode::POP);
		}

		bloop::EPunctuation m_ePunctuation{};
		std::unique_ptr<Expression> left;
		std::unique_ptr<Expression> right;
	};
	struct AssignExpression : BinaryExpression {
		AssignExpression(bloop::EPunctuation p, const bloop::CodePosition& cp)
			: BinaryExpression(p, cp) {}

		void Resolve(TResolver& resolver) override;
		void EmitByteCode(TBCBuilder& builder, bool want_value) override;

	private:
		void Store(TBCBuilder& builder, bool want_value);
	};
	// condition ? then : otherwise (left is the condition, right is the otherwise branch).
	// only the branch that's picked is evaluated
	struct ConditionalExpression : BinaryExpression {
		ConditionalExpression(const bloop::CodePosition& cp)
			: BinaryExpression(bloop::EPunctuation::p_question_mark, cp) {}

		void Resolve(TResolver& resolver) override {
			left->Resolve(resolver);
			m_pThen->Resolve(resolver);
			right->Resolve(resolver);
		}
		void EmitByteCode(TBCBuilder& builder, bool want_value) override {
			left->EmitByteCode(builder, true);
			const auto toOtherwise = EmitJump(builder, TOpCode::JZ);

			m_pThen->EmitByteCode(builder, true);
			const auto toEnd = EmitJump(builder, TOpCode::JMP);

			PatchJump(builder, toOtherwise, builder.m_uOffset);
			right->EmitByteCode(builder, true);

			PatchJump(builder, toEnd, builder.m_uOffset);

			// one POP after both branches instead of one in each
			if (!want_value)
				Emit(builder, TOpCode::POP);
		}

		std::unique_ptr<Expression> m_pThen;
	};

	struct FunctionExpression : Expression {

		FunctionExpression(std::unique_ptr<FunctionDeclarationStatement>&& funcDecl, const bloop::CodePosition& cp);
		~FunctionExpression();

		void Resolve(TResolver& resolver) override;
		void EmitByteCode(TBCBuilder& builder, bool want_value) override;

		std::unique_ptr<FunctionDeclarationStatement> m_pFuncDecl;
	};
	struct ArrayExpression : Expression {

		ArrayExpression(std::vector<std::unique_ptr<Expression>>&& inits, const bloop::CodePosition& cp) 
			: Expression(cp), m_pInitializers(std::forward<decltype(inits)>(inits)) {}

		void Resolve(TResolver& resolver) override {
			for (auto& v : m_pInitializers)
				v->Resolve(resolver);
		}

		void EmitByteCode(TBCBuilder& builder, bool want_value) override {
			if (m_pInitializers.size() >= bloop::INVALID_SLOT)
				throw exception::ByteCodeError(bloop::fmt::format(BLOOPTEXT("array literal has more than {} elements"), bloop::INVALID_SLOT - 1u), m_oApproximatePosition);

			for (auto& v : m_pInitializers)
				v->EmitByteCode(builder, true);

			Emit(builder, TOpCode::CREATE_ARRAY, static_cast<bloop::BloopIndex>(m_pInitializers.size()));

			if (!want_value)
				Emit(builder, TOpCode::POP);
		}

		std::vector<std::unique_ptr<Expression>> m_pInitializers;
	};

	// `text ${expression} text`: every part converted to a string (like std.string.from), joined into one string
	struct TemplateExpression : Expression {

		TemplateExpression(std::vector<std::unique_ptr<Expression>>&& parts, const bloop::CodePosition& cp)
			: Expression(cp), m_oParts(std::move(parts)) {}

		void Resolve(TResolver& resolver) override {
			for (auto& part : m_oParts)
				part->Resolve(resolver);
		}

		void EmitByteCode(TBCBuilder& builder, bool want_value) override {
			if (m_oParts.size() >= bloop::INVALID_SLOT)
				throw exception::ByteCodeError(bloop::fmt::format(BLOOPTEXT("template literal has more than {} parts"), bloop::INVALID_SLOT - 1u), m_oApproximatePosition);

			for (auto& part : m_oParts)
				part->EmitByteCode(builder, true);

			Emit(builder, TOpCode::CONCAT, static_cast<bloop::BloopIndex>(m_oParts.size()));

			if (!want_value)
				Emit(builder, TOpCode::POP);
		}

		std::vector<std::unique_ptr<Expression>> m_oParts;
	};

	struct ObjectExpression : Expression {

		struct KV {
			bloop::ConstantData key;
			std::unique_ptr<Expression> value;
		};
		
		ObjectExpression(const bloop::CodePosition& cp)
			: Expression(cp) {}

		void Resolve(TResolver& resolver) override {

			for (auto& kv : m_oKeyValues) {
				assert(kv && kv->value);
				kv->value->Resolve(resolver);
			}

		}

		void EmitByteCode(TBCBuilder& builder, bool want_value) override {
			if (m_oKeyValues.size() >= bloop::INVALID_SLOT)
				throw exception::ByteCodeError(bloop::fmt::format(BLOOPTEXT("object literal has more than {} properties"), bloop::INVALID_SLOT - 1u), m_oApproximatePosition);

			for (const auto& kv : m_oKeyValues) {
				const auto idx = builder.AddConstant(kv->key);
				Emit(builder, TOpCode::LOAD_CONST, idx); // key
				kv->value->EmitByteCode(builder, true); // value
			}

			Emit(builder, TOpCode::CREATE_OBJECT, static_cast<bloop::BloopIndex>(m_oKeyValues.size()));

			if (!want_value)
				Emit(builder, TOpCode::POP);
		}

		std::vector<std::unique_ptr<KV>> m_oKeyValues;
	};

	struct VariableDeclaration : Statement {
		VariableDeclaration(const bloop::BloopString& name, std::unique_ptr<ExpressionStatement>&& init, const bloop::CodePosition& cp)
			: Statement(cp), m_sName(name), m_pExpression(std::forward<decltype(init)>(init)) {}

		[[nodiscard]] const bloop::BloopString* GetDeclaredName() const noexcept override { return &m_sName; }
		[[nodiscard]] VariableDeclaration* AsVariableDeclaration() noexcept override { return this; }

		void Resolve(TResolver& resolver) override {
			if (resolver.ResolveSymbol(m_sName)) {
				throw bloop::exception::ResolverError(bloop::fmt::format(BLOOPTEXT("identifier \"{}\" already declared"), m_sName), m_oApproximatePosition);
			}
			
			//prevent a = a by doing this after -> or not lol
			auto symbol = resolver.DeclareSymbol(m_sName, false);
			m_uSlot = symbol->m_uSlot;

			if(m_pExpression)
				m_pExpression->Resolve(resolver);

			symbol->m_bIsConst = IsConst();
		}

		void EmitByteCode(TBCBuilder& builder) override {
			if (m_pExpression)
				m_pExpression->EmitByteCode(builder);
		}

		[[nodiscard]] virtual constexpr bool IsConst() const noexcept { return false; }
		[[nodiscard]] constexpr bool IsDeclaration() const noexcept override { return true; }

		bloop::BloopString m_sName;
		std::unique_ptr<ExpressionStatement> m_pExpression;
		bloop::BloopIndex m_uSlot{ bloop::INVALID_SLOT };
	};

	struct ConstVariableDeclaration : VariableDeclaration {
		ConstVariableDeclaration(const bloop::BloopString& name, std::unique_ptr<ExpressionStatement>&& init, const bloop::CodePosition& cp)
			: VariableDeclaration(name, std::forward<decltype(init)>(init), cp){}

		[[nodiscard]] constexpr bool IsConst() const noexcept override { return true; }
	};

}